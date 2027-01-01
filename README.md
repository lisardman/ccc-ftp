# CCC-FTP

Grafisk FTP-klient för AmigaOS 3.x, skriven i C med GadTools. Användarguiden finns i `LÄSMIG.utf8`.

![Skärmbild](docs/skarmbild.png)

## Bygga

    docker run --rm -v $PWD:/w -w /w amigadev/crosstools:m68k-amigaos make

`sdk5/include` är headerfilerna från AmiSSL 5.27 SDK. AmiSSL 6 har ett nytt binärt gränssnitt,
så `src/tls.c` kompileras en gång mot varje SDK och rätt version väljs vid körning.

## Filer

| Fil | Innehåll |
| --- | --- |
| `src/main.c` | start, huvudloop, ARexx |
| `src/gui.c` | huvudfönster, dialoger, kommandon |
| `src/sites.c` | platser och inställningar |
| `src/ftp.c` | FTP-protokollet och kataloglistor |
| `src/xfer.c` | överföringskön |
| `src/net.c`, `src/tls.c` | socklar och AmiSSL |
| `src/local.c`, `src/util.c` | lokala filer, hjälpfunktioner |
| `src/strings.h` | alla texter på engelska och svenska |

## Licens

CCC-FTP är fritt att använda enligt `LICENSE` (Unlicense). Headerfilerna i `sdk5/` kommer från AmiSSL
och OpenSSL och har Apache License 2.0, se `sdk5/LICENSE`.
