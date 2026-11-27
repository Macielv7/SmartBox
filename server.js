// SMARTBOX web: gera codigos de uso unico e conversa com a placa via Blynk.
// V4 (servidor -> placa): lista de codigos ativos "123456:epoch;654321:epoch" ("-" = vazia)
// V5 (placa -> servidor): evento "A|codigo|epoch" (caixa aberta) ou "E|codigo|epoch" (entrega confirmada)
const express = require('express');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const TOKEN = process.env.BLYNK_TOKEN;
const HOST = process.env.BLYNK_HOST || 'blynk.cloud';
const PORT = process.env.PORT || 3000;
const ARQUIVO = path.join(__dirname, 'data.json');
const USUARIOS_ARQUIVO = path.join(__dirname, 'usuarios.json');
const MAX_ATIVOS = 10; // limite da lista guardada na placa

if (!TOKEN) {
  console.error('Defina BLYNK_TOKEN no arquivo .env');
  process.exit(1);
}

let entregas = fs.existsSync(ARQUIVO) ? JSON.parse(fs.readFileSync(ARQUIVO, 'utf8')) : [];
const salvar = () => fs.writeFileSync(ARQUIVO, JSON.stringify(entregas, null, 2));
let usuarios = fs.existsSync(USUARIOS_ARQUIVO) ? JSON.parse(fs.readFileSync(USUARIOS_ARQUIVO, 'utf8')) : [];
const salvarUsuarios = () => fs.writeFileSync(USUARIOS_ARQUIVO, JSON.stringify(usuarios, null, 2));
const agora = () => Math.floor(Date.now() / 1000);
const hora = (t) => new Date(t * 1000).toLocaleTimeString('pt-BR', {
  timeZone: 'America/Sao_Paulo', hour: '2-digit', minute: '2-digit' });

// ---------- Blynk (API HTTP) ----------
async function blynk(acao, query) {
  const r = await fetch(`https://${HOST}/external/api/${acao}?token=${TOKEN}&${query}`);
  if (!r.ok) throw new Error(`Blynk ${acao}: ${r.status} ${await r.text()}`);
  return r.text();
}

const ativos = () =>
  entregas.filter((e) => e.status === 'aguardando' && e.expira > agora()).slice(0, MAX_ATIVOS);

let ultimoEnvio = null;
async function sincronizar(forcar = false) {
  const valor = ativos().map((e) => `${e.codigo}:${e.expira}`).join(';') || '-';
  if (!forcar && valor === ultimoEnvio) return;
  try {
    await blynk('update', `v4=${encodeURIComponent(valor)}`);
    ultimoEnvio = valor;
  } catch (err) { console.error(err.message); }
}

function expirar() {
  let mudou = false;
  for (const e of entregas) {
    if (e.status === 'aguardando' && e.expira <= agora()) { e.status = 'expirado'; mudou = true; }
  }
  if (mudou) salvar();
}

let ultimoV5 = '';
async function lerEventos() {
  try {
    const txt = (await blynk('get', 'v5')).trim();
    if (!txt || txt === ultimoV5) return;
    ultimoV5 = txt;
    const [tipo, codigo, epoch] = txt.split('|');
    const e = entregas.find((x) => x.codigo === codigo && ['aguardando', 'aberta'].includes(x.status));
    if (!e) return;
    const t = Number(epoch) || agora();
    if (tipo === 'A' && e.status === 'aguardando') {
      e.status = 'aberta'; e.abertaEm = t;
    } else if (tipo === 'E') {
      e.status = 'entregue'; e.entregueEm = t;
      await blynk('logEvent', 'code=entrega_recebida&description=' +
        encodeURIComponent(`${e.etiqueta}: entregue as ${hora(t)}`));
    } else return;
    salvar();
    await sincronizar();
  } catch (err) {
    // Um datastream String novo ainda nao tem valor: isso e normal ate o ESP
    // enviar o primeiro evento em V5.
    if (String(err.message).includes("Requested pin doesn't have any value yet")) return;
    console.error(err.message);
  }
}

// ---------- Servidor ----------
const app = express();
app.use(express.json());

app.use(express.static(path.join(__dirname, 'public')));

const sessoes = new Map(), COOKIE = 'smartbox_session', MAX_AGE = 7 * 24 * 60 * 60;
function cookie(req, nome) {
  const item = (req.headers.cookie || '').split(';').map(x => x.trim()).find(x => x.startsWith(`${nome}=`));
  return item ? decodeURIComponent(item.slice(nome.length + 1)) : '';
}
function usuarioAtual(req) {
  const token = cookie(req, COOKIE), s = sessoes.get(token);
  if (!s || s.expira <= Date.now()) { sessoes.delete(token); return null; }
  return usuarios.find(u => u.id === s.usuarioId) || null;
}
function exigirLogin(req, res, next) {
  req.usuario = usuarioAtual(req);
  if (!req.usuario) return res.status(401).json({ erro: 'Entre na sua conta para continuar.' });
  next();
}
function criarSessao(res, u) {
  const token = crypto.randomBytes(32).toString('hex');
  sessoes.set(token, { usuarioId: u.id, expira: Date.now() + MAX_AGE * 1000 });
  res.setHeader('Set-Cookie', `${COOKIE}=${token}; HttpOnly; SameSite=Lax; Path=/; Max-Age=${MAX_AGE}${process.env.NODE_ENV === 'production' ? '; Secure' : ''}`);
}
app.get('/api/sessao', (req, res) => {
  const u = usuarioAtual(req);
  res.json(u ? { autenticado: true, nome: u.nome, apartamento: u.apartamento } : { autenticado: false });
});
app.post('/api/cadastro', async (req, res) => {
  const nome = String(req.body.nome || '').trim().slice(0, 80);
  const email = String(req.body.email || '').trim().toLowerCase().slice(0, 160);
  const apartamento = String(req.body.apartamento || '').trim().slice(0, 60);
  const senha = String(req.body.senha || '');
  if (!nome || !email.includes('@') || !apartamento || senha.length < 8)
    return res.status(400).json({ erro: 'Preencha os dados e use uma senha com pelo menos 8 caracteres.' });
  if (usuarios.some(u => u.email === email)) return res.status(409).json({ erro: 'Este e-mail já tem cadastro.' });
  const salt = crypto.randomBytes(16).toString('hex');
  const senhaHash = await new Promise((resolve, reject) => crypto.scrypt(senha, salt, 64, (err, key) => err ? reject(err) : resolve(key.toString('hex'))));
  const u = { id: crypto.randomUUID(), nome, email, apartamento, salt, senhaHash };
  usuarios.push(u); salvarUsuarios(); criarSessao(res, u);
  res.status(201).json({ nome, apartamento });
});
app.post('/api/login', async (req, res) => {
  const email = String(req.body.email || '').trim().toLowerCase(), senha = String(req.body.senha || '');
  const u = usuarios.find(x => x.email === email);
  if (!u) return res.status(401).json({ erro: 'E-mail ou senha incorretos.' });
  const recebido = await new Promise((resolve, reject) => crypto.scrypt(senha, u.salt, 64, (err, key) => err ? reject(err) : resolve(key)));
  const esperado = Buffer.from(u.senhaHash, 'hex');
  if (recebido.length !== esperado.length || !crypto.timingSafeEqual(recebido, esperado)) return res.status(401).json({ erro: 'E-mail ou senha incorretos.' });
  criarSessao(res, u); res.json({ nome: u.nome, apartamento: u.apartamento });
});
app.post('/api/logout', (req, res) => {
  sessoes.delete(cookie(req, COOKIE));
  res.setHeader('Set-Cookie', `${COOKIE}=; HttpOnly; SameSite=Lax; Path=/; Max-Age=0${process.env.NODE_ENV === 'production' ? '; Secure' : ''}`);
  res.json({ ok: true });
});

app.get('/api/entregas', exigirLogin, (req, res) => {
  expirar();
  res.json(entregas.filter(e => e.usuarioId === req.usuario.id).sort((a, b) => b.criadaEm - a.criadaEm));
});

app.post('/api/entregas', exigirLogin, async (req, res) => {
  const etiqueta = String(req.body.etiqueta || '').trim().slice(0, 40);
  const horas = Number(req.body.validadeHoras);
  if (!etiqueta) return res.status(400).json({ erro: 'Informe a etiqueta do pedido.' });
  if (!(horas >= 1 && horas <= 168)) return res.status(400).json({ erro: 'Validade invalida.' });
  if (entregas.filter(e => e.usuarioId === req.usuario.id && e.status === 'aguardando' && e.expira > agora()).length >= MAX_ATIVOS)
    return res.status(400).json({ erro: `Limite de ${MAX_ATIVOS} codigos ativos. Cancele algum.` });

  let codigo;
  do { codigo = String(crypto.randomInt(0, 1000000)).padStart(6, '0'); }
  while (entregas.some((e) => e.codigo === codigo && ['aguardando', 'aberta'].includes(e.status)));

  const e = { id: crypto.randomUUID(), usuarioId: req.usuario.id, codigo, etiqueta, status: 'aguardando',
              criadaEm: agora(), expira: agora() + Math.round(horas * 3600) };
  entregas.push(e);
  salvar();
  await sincronizar();
  res.status(201).json(e);
});

app.delete('/api/entregas/:id', exigirLogin, async (req, res) => {
  const e = entregas.find((x) => x.id === req.params.id);
  if (!e || e.usuarioId !== req.usuario.id || e.status !== 'aguardando') return res.status(400).json({ erro: 'Não é possível cancelar este código.' });
  e.status = 'cancelado';
  salvar();
  await sincronizar();
  res.json(e);
});

setInterval(lerEventos, 3000);
setInterval(() => { expirar(); sincronizar(); }, 30000);
sincronizar(true);
function ouvir(porta) {
  const servidor = app.listen(porta, () => console.log(`SMARTBOX web em http://localhost:${porta}`));
  servidor.on('error', (err) => {
    if (err.code === 'EADDRINUSE' && Number(porta) < 65535) {
      console.warn(`Porta ${porta} ocupada; tentando ${Number(porta) + 1}.`);
      ouvir(Number(porta) + 1);
    } else {
      console.error(err.message);
      process.exitCode = 1;
    }
  });
}
ouvir(Number(PORT));
