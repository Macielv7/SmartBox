# SMARTBOX web

Painel do morador para gerar códigos de entrega de uso único. Backend Node.js + Blynk.

## Como rodar

1. Instale o Node.js 20.6 ou superior.
2. Crie `.env` com `BLYNK_TOKEN` e, opcionalmente, `BLYNK_HOST` (padrão `blynk.cloud`).
3. Execute `npm install` e `npm start`.
4. Abra http://localhost:3000 e crie sua conta de morador.

## Firmware

No Blynk.Console, crie os datastreams String V4 e V5. Copie `firmware/secrets.example.h` para `firmware/secrets.h` e preencha o token Blynk e os dados da rede Wi-Fi antes de compilar. O arquivo `secrets.h` é local e não deve ser enviado ao Git.

As contas e senhas protegidas ficam em `usuarios.json`; cada morador acessa somente as próprias entregas. O token Blynk fica no servidor (`.env`), nunca no navegador. Em produção, publique com HTTPS para ativar o cookie de sessão seguro.
