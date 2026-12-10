# Harry Potter e la Pietra Filosofale Revived

*[Read in English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![L'ingresso di Hogwarts a 1720x720, disegnato a 3440x1440](docs/screenshot.png)

**Harry Potter e la Pietra Filosofale** (KnowWonder / Electronic Arts, 2001), il gioco per PC su Unreal Engine 1,
ora gira su Windows 10 e 11 da una cartella, a risoluzioni alte e panoramiche, in italiano e in inglese.

Il gioco disegna con Direct3D 7 (DirectDraw 7). Questo progetto gli dà una nuova `Window.dll`: inoltra le funzioni
di finestra del motore alla DLL originale e contiene DirectDraw e Direct3D 7 scritti sopra Direct3D 9, così il
gioco disegna a qualsiasi dimensione con le schede video di oggi. I file del gioco restano invariati; Windows carica
la DLL insieme a loro, quindi il gioco parte come sempre.

## Giocare

1. Scarica `HarryPotter-Revived.zip` dalla pagina [Releases](../../releases) ed estrailo.
2. Avvia `Harry Potter\HarryPotter.exe`, scegli la lingua (italiano o inglese) e schermo intero o finestra, e premi
   Gioca.

Nessuna installazione, nessun CD, nessun diritto di amministratore, e nel registro non viene scritto niente.
Salvataggi, impostazioni e log restano nella cartella del gioco.

## Cosa sistema

- **Nessuna installazione.** Il gioco è la cartella creata dal suo installatore, senza il driver della protezione
  dalla copia (che Windows 10 e 11 non caricano più), con i testi e le voci inglesi e italiani uno accanto
  all'altro.
- **Grafica.** Il nuovo renderer implementa ciò che il driver Direct3D del motore usa di DirectDraw e Direct3D 7 e
  lo disegna con Direct3D 9. Il motore non avvia più una seconda copia di sé a ogni avvio per provare la scheda.
- **Risoluzioni.** Le opzioni offrono le modalità consuete fino a quella del monitor e la forma del monitor a varie
  altezze. A schermo intero il 3D è disegnato alla risoluzione del monitor qualunque sia la modalità del gioco: la
  modalità decide solo quanto sono grandi testi, menu e HUD. Al primo avvio viene scelta la forma del monitor a circa
  720 righe, così i testi restano leggibili sui monitor grandi.
- **Schermi panoramici.** La visuale 3D mostra di più ai lati invece di tagliare sopra e sotto (Hor+); i menu
  mantengono la forma 4:3 al centro invece di perdere la parte bassa; HUD e sottotitoli usano tutta la larghezza.
- **Velocità del gioco.** Il motore non ha un limite ai fotogrammi e ai frame rate di oggi (240 al secondo su un
  monitor a 240 Hz) il suo tempo corre più veloce di quello reale, così le battute di Silente venivano tagliate prima
  della fine: il port tiene il gioco a 60 fotogrammi al secondo.
- **Luminosità.** Il cursore della luminosità funziona di nuovo (l'originale cambiava la gamma del monitor a schermo
  intero).
- **Texture trasparenti.** Gli occhiali di Harry e di Silente, e le altre skin con parti trasparenti, non sono più
  opachi (il precaricamento del motore le caricava senza la loro maschera).
- **Schermo intero.** Una finestra senza bordi sopra il monitor, senza cambiare la modalità dello schermo; Alt+Tab
  funziona. L'immagine mantiene la sua forma. Si può anche giocare in una finestra.
- **Registro.** DirectInput è spento (il motore legge mouse e tastiera dai messaggi della finestra), quindi Windows
  non registra il gioco nel registro.
- **Lingua.** `language=` sceglie testi e voci; `auto` segue Windows.

## Impostazioni

`HPRevived.ini`, accanto a `HarryPotter.exe` (aprilo con il Blocco note):

| Sezione | Chiave | Valori (predefinito per primo) | Effetto |
| --- | --- | --- | --- |
| `[game]` | `language` | `auto`, `it`, `en` | testi e voci; auto = italiano su un Windows italiano, altrimenti inglese |
| `[display]` | `mode` | `fullscreen`, `window` | fullscreen è una finestra senza bordi sopra il monitor |
| `[display]` | `stretch` | `0`, `1` | 1 = riempie lo schermo invece di mantenere la forma dell'immagine |
| `[display]` | `vsync` | `1`, `0` | aspetta l'aggiornamento del monitor |
| `[display]` | `max_fps` | `60`, `0`, un numero | fotogrammi al secondo al massimo; più veloce, il tempo del gioco corre avanti e le battute vengono tagliate (0 = nessun limite) |
| `[display]` | `widescreen_fov` | `1`, `0` | 0 = il campo visivo originale (taglia sopra e sotto sugli schermi larghi) |
| `[display]` | `menus_4_3` | `1`, `0` | 0 = menu larghi quanto lo schermo (la parte bassa viene tagliata) |
| `[display]` | `render_scale` | `0`, `1`..`4` | 0 = 3D alla risoluzione del monitor; 1 = a quella del gioco, come l'originale; 2-4 = quel fattore |
| `[launcher]` | `ask` | `1`, `0` | 0 = `HarryPotter.exe` avvia il gioco senza chiedere (tieni premuto Maiusc per vedere di nuovo la scelta) |
| `[port]` | `log` | `1`, `0`, `2` | `System\HPRevived.log`: 0 niente, 1 avvio e problemi, 2 tutto |

Risoluzione, profondità di colore e luminosità sono impostazioni del gioco: Opzioni. Le impostazioni del motore
sono in `System\HP.ini` e `System\User.ini` (creati al primo avvio).

## Compilare

Servono Python 3 (con `capstone` solo per `tools\disasm.py`), 7-Zip e Visual Studio 2022 con C++. Il gioco non è
in questo repository: `tools\build.py` legge una copia installata dell'edizione italiana (`System\HP.exe` MD5
`f2a4ba6173a0bdc1907b132be30784da`), che contiene testi e voci inglesi e italiani.

```
powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1 -Src "percorso\del\gioco\installato"
```

Esegue `build.bat` (la DLL e il launcher) e `tools\build.py` (la cartella del gioco, solo dai file installati), poi
scrive `dist\Harry Potter\` e `dist\HarryPotter-Revived.zip`. Si ferma se la cartella contiene un salvataggio, un
log o impostazioni di una partita di qualcuno. Per lo sviluppo, `python tools\build.py --src "percorso\del\gioco"
--port` crea `game\` e `build.bat` ci mette la DLL e il launcher.

| Percorso | Contenuto |
| --- | --- |
| `wrapper\src\` | i sorgenti di `Window.dll` (C): `dd7_ddraw.c` / `dd7_device.c` DirectDraw e Direct3D 7, `gpu9.c` Direct3D 9 (e il passaggio della luminosità), `game.c` finestra, modalità e mouse, `widescreen.c` campo visivo e menu 4:3, `config.c` le impostazioni del motore, `main.c` hook, `test.c` test in background |
| `wrapper\src\window.def` | le esportazioni della `Window.dll` originale, inoltrate a `WindowHP.dll` |
| `wrapper\HPRevived.ini` | le impostazioni predefinite |
| `launcher\` | `HarryPotter.exe`: chiede lingua e modalità dello schermo (scritte in `HPRevived.ini`), poi avvia `System\HP.exe` |
| `tools\` | `build.py`, `make_dist.ps1`, `run_test.ps1` (test automatici), `disasm.py`, `upkg.py` (pacchetti Unreal: texture, script), script di esportazione Ghidra `ghidra\` |
| `NOTES.md` | come funzionano il gioco e il port, e le scoperte dietro ogni correzione |

## Test

`tools\run_test.ps1` avvia il gioco, invia input a secondi stabiliti, salva i fotogrammi del renderer, lo chiude e
riporta cosa è successo, compreso un controllo del registro. Un test resta in background, così il computer resta
utilizzabile: la finestra del gioco non viene mai attivata e resta dietro le altre, il gioco è muto e l'input arriva
al gioco come messaggi della finestra. Il motore usa impostazioni di test proprie (`System\HPTest.ini`), così quelle
del giocatore non vengono mai toccate. Il primo livello a schermo intero a 1720x720:

```
pwsh -File tools/run_test.ps1 -Seconds 40 -Fullscreen -Map Lev_Tut1 -EngineSet "WinDrv.WindowsClient.FullscreenViewportX=1720 WinDrv.WindowsClient.FullscreenViewportY=720"
```

Variabili d'ambiente lette da `Window.dll`:

| Variabile | Effetto |
| --- | --- |
| `HP_TEST=1` | la modalità di test in background descritta sopra (`HP_TEST_FULLSCREEN=1`: a schermo intero) |
| `HP_INPUT=eventi` | l'input del test (la sintassi di `-Events`) |
| `HP_LOG_LEVEL=n` | livello del log, sostituisce `[port] log` (3 registra anche ogni file aperto) |
| `HP_FRAMES=s`, `HP_FRAMES_DIR=cartella` | salva l'immagine mostrata dal gioco ogni s secondi |
| `HP_TRACE_AT=ms` | registra ogni disegno del fotogramma dopo quel tempo (`HP_TRACE_IDS=1`: con gli id delle texture) |

## Licenza

Il codice di questo repository è sotto [licenza MIT](LICENSE). Harry Potter e la Pietra Filosofale e i suoi dati
appartengono ai rispettivi titolari dei diritti.

## Supporto

Questo progetto è gratuito. Se ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
