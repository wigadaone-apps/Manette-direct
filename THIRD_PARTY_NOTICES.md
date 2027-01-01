# Composants tiers

Manette Directe est faite à partir de LunaONE 2.1, lui-même basé sur LunaNX 3.1 de KazaR-RooT (GPL-3.0). Les mentions et marqueurs d'origine restent dans les fichiers repris. [Mentions de LunaNX 3.1](https://github.com/kazar-root/LunaNX/blob/v3.1/THIRD_PARTY_NOTICES.md)

| Composant | Usage | Licence et origine |
| --- | --- | --- |
| libcurl | HTTP et TLS vers Amazon, Luna et GitHub | Celle du système. [Licence](licenses/curl.txt) |
| Jansson 2.14 | Lecture et écriture du JSON | MIT. Archive d'origine dans `third_party/jansson/`. [Licence](licenses/Jansson-MIT.txt) |
| OpenNOW-Switch | Base des règles de file d'attente et de son | MIT. [Licence](licenses/OpenNOW-Switch-MIT.txt) |
| libpeer | ICE, DTLS, SCTP, RTP et RTCP | MIT. Version de LunaNX et LunaONE, modifiée pour Manette Directe (réveil immédiat, priorité réseau, taille de réception). [Licence](third_party/libpeer/LICENSE) |
| Mbed TLS 3.6.7 | PKCE et DTLS | Apache-2.0, au choix de la double licence. [Licence](licenses/MbedTLS-3.6.7.txt) |
| libSRTP 2.7.0 | Protection SRTP | BSD-3-Clause. [Licence](licenses/libSRTP-2.7.0.txt) |
| qrcodegen | QR code de la connexion Amazon | MIT. [Licence](licenses/qrcodegen-MIT.txt) |
| Opus 1.6.1 | Décodage du son | BSD-3-Clause. [Licence](licenses/Opus-1.6.1.txt) |
