# cod4-online

Call of Duty 4: Modern Warfare 1.7 als **één `.exe` met één `.dat`**: dubbelklikken en spelen, zonder installatie.

- **Stateless:** profielen, instellingen, CD-key, gedownloade servermods en logs staan in
  `Documents\My Games\Call of Duty 4 - Modern Warfare`.
- **Steam-lobby en serverbrowser** via `steam_api` met Spacewar (AppID 480), standaard via de Steam-relay (geen port forwarding).
- **Online met CD-key** op bestaande publieke servers.
- **Auto-update:** de exe controleert bij elke start de nieuwste release van deze repo. Hij werkt zichzelf bij
  (het CoD-icoon komt er lokaal weer op) en zet nieuwe modbestanden in de `.dat`.
- **Pre-launcher:** een klein venster met Spelen, CD-key invoeren (vijf vakjes van vier tekens; een hele key plakken
  verdeelt zich vanzelf), update-status, logs openen/zippen en feedback (met logs) sturen. Overslaan kan; houd Shift ingedrukt om het weer te zien. `--play` of
  spelargumenten (`+connect ...`) starten direct.
- **Logs:** alles in `My Games\...\logs`, ook `console_mp.log` van de laatste sessie.
- **Versienummer** klein in het main menu, voor troubleshooting.

Deze repo bevat alleen eigen code: de launcher, de mod-DLL en bouwscripts. Geen spelbestanden van Activision: iedereen bouwt zijn `.exe` en `.dat` uit zijn eigen, legaal gekochte exemplaar.
De auto-update haalt alleen de eigen launcher en modbestanden uit de releases van deze repo.

## Tabblad SERVERS

In de pre-launcher staat naast **PLAY** een tabblad **SERVERS**. Daar kies je een server en start het spel meteen
in die match; de serverbrowser van het spel zelf is niet meer nodig.

- **INTERNET**: de lijst van de masterservers (Activision en CoD4x), met naam, map, speltype, spelers en ping.
- **LAN**: servers op je lokale netwerk.
- **STEAM**: games van andere cod4-online-spelers via Steam (Spacewar 480), en games waar je Steam-vrienden in zitten,
  ook als die alleen voor vrienden open staan. Joinen loopt via de Steam-relay, zonder port forwarding.
- **FAVORITES** en **RECENT**: je eigen lijsten, ook als een server even offline is. Een Steam-host bewaar je op
  zijn Steam-account, dus die vind je terug als hij weer host. Met **ADDRESS...** voeg je een server toe op ip:poort
  of hostnaam (ook `connect 1.2.3.4:28960` plakken werkt).
- **HOST**: kies servernaam, map, speltype, aantal spelers, wachtwoord, hardcore en wie kan joinen (iedereen,
  alleen Steam-vrienden of alleen op uitnodiging). Je speelt zelf mee op je eigen server.
- Zoeken op naam of map, lege/volle/met-wachtwoord verbergen, sorteren op elke kolom, rechtsklik voor
  joinen, favoriet en adres kopiëren.
- Filters zoals in de serverbrowser van het spel: speltype, map, standaard/hardcore, maximale ping, stock/mods en
  1.7/CoD4x. Ze blijven bewaard.
- Op het tabblad SERVERS kun je het venster groter slepen of maximaliseren; de lijst groeit mee en de grootte
  wordt onthouden.

Bewaard in `My Games\Call of Duty 4 - Modern Warfare`: `favorites.txt`, `recent-servers.txt` en `servers.ini`
(laatste tab, filters, venstergrootte, host-instellingen en eventueel `masters=host:poort;host:poort`).

## Opdrachtregel (voor TwoFly en andere launchers)

Met deze opties slaat de exe de pre-launcher over en gaat meteen naar joinen, hosten of updaten.

| Optie | Wat het doet |
|---|---|
| `--play [spelargumenten]` | Start het spel meteen, bijvoorbeeld `--play +connect 1.2.3.4:28960`. |
| `--join-lobby <lobby-id>` | Joint een cod4-online Steam-lobby (Spacewar 480, tag `game=cod4online`). De launcher vraagt bij Steam zelf de host en Steam-poort op en start het spel zoals een join op het tabblad SERVERS. Is de lobby weg (of Steam niet actief), dan opent de pre-launcher op het tabblad SERVERS. |
| `--password <wachtwoord>` | Wachtwoord van de server, bij `--join-lobby` of `--play +connect ...`. Komt nooit in een log. |
| `--lobby-type public\|friends\|private\|none` | Wie mag joinen als je host vanaf de opdrachtregel, naast `--play +set ... +map ...`. Zelfde betekenis als `lobby_type` in `cod4online.ini`: iedereen, alleen Steam-vrienden, alleen op uitnodiging, of `none` (alleen LAN, geen Steam-lobby). Zonder deze optie is het `public`. |
| `--update-only` | Doet de gewone auto-update (zelfde controles, bestanden en plek als bij een normale start) en stopt dan. Start nooit het spel en toont geen venster of melding, dus werkt ook verborgen. |
| `--version` | Schrijft het versienummer van de launcher naar stdout (ook als die is omgeleid naar een bestand of pipe). |

Exitcodes van `--update-only`: `0` = up-to-date of bijgewerkt, `1` = update mislukt (offline, download fout,
datafile ontbreekt), `2` = updates staan uit (`COD4ONLINE_NOUPDATE=1`). Na een update van de launcher zelf wacht de
oude exe op de nieuwe en geeft diens exitcode door. Een regel met de uitkomst staat in
`My Games\Call of Duty 4 - Modern Warfare\logs`. De modversie staat daarna in `My Games\...\mod-version.txt`;
de launcherversie geeft `--version`.

De exe is een Windows-programma (geen consoleprogramma). Lees `--version` dus via een pipe of bestand: met
`CreateProcess` en een pipe (zoals TwoFly), `cmd /c "... --version > versie.txt"` of in PowerShell
`& ".\CoD4 MW 1.7.exe" --version | Out-String`. Windows PowerShell 5.1 leidt `>` en `$v = & ...` niet om voor zulke programma's.

Voorbeelden:

```
"CoD4 MW 1.7.exe" --join-lobby 109775241234567890 --password geheim
"CoD4 MW 1.7.exe" --lobby-type friends --play +set sv_hostname "Peter" +set g_gametype war +map mp_crash
"CoD4 MW 1.7.exe" --update-only
```

## Releases

Elke release bevat `mod-manifest.txt` plus de bestanden die erin staan:

```
version 0.1.0
launcher 0.1.0 <sha256> <grootte> cod4-online-launcher.exe
file <sha256> <grootte> __mod__\d3d9.dll d3d9.dll
feedback <discord-webhook-url>        (optioneel)
cod4x 21.8 <sha256> <grootte> cod4x_021.dll /callofduty4x/CoD4x_Client_pub/releases/download/21.8/cod4x_021.dll
cod4xfile 02a834ca1c1278ec9bd2113f402850454f5c39aa787603dc5132cbb114fda01a 550611 zone\cod4x_patchv2.ff /callofduty4x/CoD4x_Client_pub/releases/download/21.8/cod4x_patchv2.ff
cod4xfile 8188b0bedb08aebbd51aad023ed6bb8a0e9fb996d682ae5c787407bfb66e3733 860805 main\jcod4x_00.iwd /callofduty4x/CoD4x_Client_pub/releases/download/21.8/jcod4x_00.iwd
```

De `cod4xfile`-regels horen bij dezelfde CoD4x-release: zonder `zone\cod4x_patchv2.ff` weigeren CoD4x-servers je met "cod4x_patchv2.ff is different from server". De launcher zet ze (hash-gecontroleerd) in de CoD4x-map `My Games\...\cod4x\CallofDuty4MW\zone` en `\main` (CoD4x accepteert `jcod4x_*.iwd` alleen daar), en de .ff ook in `My Games\...\zone`.

Elke release bevat ook `checksums.txt` (sha256sum-formaat: `<sha256> *<bestand>`) met daarin `mod-manifest.txt`, `cod4-online-launcher.exe`, `d3d9.dll` en `twofly.json`. De updater haalt `checksums.txt` uit dezelfde release op, controleert daartegen de hash van `mod-manifest.txt` en weigert de hele release als een asset die de manifest wil installeren ontbreekt of een andere hash heeft; daarna controleert hij elke download nogmaals tegen die hash. De versie in de manifest moet gelijk zijn aan de launcherversie (de release-tag). Voor lokaal testen kan `COD4ONLINE_UPDATE_URL=http://127.0.0.1:<poort>` de GitHub-basis-URL vervangen.

`cod4-online-launcher.exe` is de launcher zonder icoon. De `cod4x`-regel zet de officiële CoD4x-client vast op versie en SHA-256; de launcher haalt hem van de CoD4x-releases zelf (wij verspreiden hem niet) en laadt hem alleen als de hash klopt. Uit te zetten in de pre-launcher. Releases maakt altijd een losse release-agent.

### Mac-app (Call of Duty 4.app)

Voor Macs met Apple silicon en macOS 27 of nieuwer. `mac/app/` is de bron van `Call of Duty 4.app`: een kleine starter zonder
spelbestanden. Hij haalt eenmalig de runtime Mach9 op (naar `~/Library/Application Support/TwoFly`, gedeeld met TwoFly en
Call of Duty 2.app) en start daarmee de gewone `Games/CoD4 MW Online/CoD4 MW 1.7.exe`, met hetzelfde startvenster en dezelfde
updates als op Windows. De app staat in `GamesMac`, naast de map `Games`.

Zet bij elke release ook deze drie bestanden erbij en neem ze op in `checksums.txt`:

```powershell
python mac\app\build.py --out build\mac-app
```

| Bestand uit `build\mac-app` | Waarvoor |
|---|---|
| `CoD4Online-mac-app.zip` | de app; TwoFly voor Mac zet hem klaar als het spel er staat |
| `twofly-mac.json` | het manifest: runtime met SHA-256, pad van de exe, omgeving |
| `cod4-mac-launcher.sh` | de starter; een geïnstalleerde app haalt hier een nieuwere op |

De app kijkt bij elke start naar de laatste release. Is de `version` in `twofly-mac.json` hoger dan de zijne en kloppen de
hashes met `checksums.txt`, dan gebruikt hij manifest en starter vanaf de volgende start. Ontbreken ze in een release, dan
start hij gewoon. Verander je iets in `mac/app/`, verhoog dan `version` in `mac/app/twofly.json` (los van `VERSION`) en draai
`tests\macpkg-test.ps1`. Het icoon van het spel hoort niet in deze repo of in een release: `--game-icon` is alleen voor een
eigen kopie.

Status: in ontwikkeling (versie in `VERSION`).

## Bouwen

Nodig: CMake en MinGW-w64 voor 32-bit (bijvoorbeeld WinLibs i686), of op Linux `g++-mingw-w64-i686`.

De launcher-exe krijgt via `src/launcher/launcher.rc` de versie-info (FileVersion/ProductVersion) die bij `VERSION` hoort; verhoog je `VERSION`, werk dan ook de getallen en strings in `launcher.rc` bij.

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1
```

Linux (cross-compile):

```sh
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake-mingw32.cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

Tests van de serverlijst (packets, adressen, favorieten), native:

```sh
g++ -std=c++17 -I src tests/serverproto-test.cpp src/launcher/serverproto.cpp -o serverproto-test && ./serverproto-test
```

## De .dat maken

1. Zet een geïnstalleerde CoD4 1.7-map klaar (DVD plus patches, of je Steam-versie).
2. Zet de mod-bestanden in `dist\mod\`: `d3d9.dll` uit de build en een 32-bit `steam_api.dll` (Steamworks SDK 1.51 of nieuwer).
3. Maak de .dat naast de exe:

```powershell
& "dist\CoD4 MW 1.7.exe" --pack "D:\CoD4-install" "dist\mod"
```

Geef de exe het icoon van je eigen `iw3mp.exe` (het icoon zelf staat niet in deze repo):

```powershell
& "dist\CoD4 MW 1.7.exe" --brand "D:\CoD4-install\iw3mp.exe" "out\CoD4 MW 1.7.exe"
```

Daarna is `CoD4 MW 1.7.exe` plus `CoD4 MW 1.7.dat` alles wat je nodig hebt.

## Hoe het werkt

- De exe pakt alleen `iw3mp.exe` en de DLL's uit naar `My Games\...\cache`. De `.iwd`, `.ff` en `.bik` blijven in de .dat.
- De mod laadt als `d3d9.dll` en stuurt Direct3D door naar Windows. Hij leest spelbestanden rechtstreeks uit de .dat en zet alle schrijfacties (profielen, config, downloads) in `My Games`. De CD-key komt versleuteld in `My Games\cdkey.dat`, niet in het register. Het spel vraagt zijn key met `RegOpenKeyA`; pas vanaf 0.6.3 beantwoordt de mod ook die aanroep (`src/mod/registry.cpp`, test: `tests/registry-test.sh`). Zonder `cdkey.dat` leest hij de key die het spel eerder zelf in het register zette. `mod.log` zegt welke van de twee, nooit de key.
- **Steam (Spacewar 480):** start je een server, dan maakt de mod een Steam-lobby aan. Vrienden zien "Join game" in Steam. Steam-games verschijnen in de serverbrowser onder **Local**. Het verkeer loopt via de Steam-relay, dus port forwarding is niet nodig.
- **Online:** de tab Internet werkt zoals altijd met je eigen CD-key.
