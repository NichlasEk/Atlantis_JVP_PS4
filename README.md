# Atlantis – Jakten på väktarens bok

Målet är att statiskt rekompilera den svenska PC-utgåvan till ett spelbart Linux-program och sedan använda samma spelkod på PS4. Linux-bygget spelar Disney-loggan och introfilmen från skivan innan originalets svenska huvudmeny öppnas. Tryck **mellanslag** för att hoppa över den film som visas. **Nytt spel** öppnar valet mellan Lätt, Medel och Svårt. På Medel följer den svenska uppdragstexten och Fortsätt spela öppnar en renderad 3D-introduktion. Fönstret använder native Wayland och spelets stereoljud går till PipeWire. I Baslägret går du framåt och bakåt med **↑ och ↓** och i sidled med **← och →**. Rör musen åt vänster eller höger för att vända dig och uppåt eller nedåt för att titta. Öppna menyn med **Esc** för att släppa muspekaren. Originalets hopptangent är **0 på det numeriska tangentbordet**.

## Kör på Linux

Du behöver en Wayland-session med PipeWire, OpenGL, SDL2 med stöd för båda drivrutinerna, Cairo, Fontconfig, pkg-config, FFmpegs utvecklingsbibliotek (libavformat, libavcodec, libavutil, libswscale och libswresample), Python 3.11 eller senare, unshield, CMake 3.20 eller senare, Ninja och Clang. Lägg din svenska `Atlantis.bin` och `Atlantis.cue` i `data/`. Extraktionen verifierar skivans SHA-256 och packar upp InstallShield-arkiven och filmerna. Kör extraktionen en gång.

```sh
python3 tools/prepare_disc.py
```

Bygg, kör modul- och filmtesterna och starta spelet med följande kommandon.

```sh
cmake -S . -B build/optimized -G Ninja -DCMAKE_C_COMPILER=clang \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE='-O1 -DNDEBUG'
cmake --build build/optimized -j4
ctest --test-dir build/optimized --output-on-failure
./build/optimized/atlantis-host --play
```

Med en lokalt byggd unshield kan du ange `--unshield /sökväg/till/unshield`. Har du en äldre extraktion kan `python3 tools/prepare_disc.py --movies-only` lägga till skivans filmer. Spelets skrivbara installation ligger i `data/play/`.

## Vad ska porteras?

Skivan har ett MODE1/2352-dataspår och 13 CD-ljudspår. Dataspårets rotprogram innehåller NeoBook. Det installerade spelets `runme.bat` startar LithTech med `-rez myproj` och `+renderdll d3d.ren`. Det ger oss följande arbetsfördelning.

| Del | Underlag från skivan | Uppgift |
| --- | --- | --- |
| Motor och uppstart | `lithtech.exe`, `runme.bat`, `autoexec.cfg` | Kör originalets startväg, ladda konfiguration och öppna resurser ur `myproj`. |
| Spel och menyer | `myproj/client.dll`, `cshell.dll`, `object.lto`, resurs-DLL:er och `menu.mbf` | Koppla motorns modulladdning till rätt exporter och anropa spelets registrering och uppdatering. Båda klient-DLL:erna exporterar samma två funktionsnamn. Logga vilken motorn väljer. |
| Värld och rendering | `server.dll`, `d3d.ren`, `myproj/Worlds`, modeller och texturer | Följ lokal spelstart, identifiera använda renderaranrop och presentera den första spelbilden. |
| Inmatning och ljud | DirectInput-importer, Miles, `cdaudio.dll`, ljudfiler och CUE | Koppla mus, tangentbord och ljud till Linux. Följ vilka ljudkällor en bana faktiskt använder. Bevara spårgränserna för CD-ljud. |
| Plattform | Linux först, sedan OpenOrbis | Håll plattformsberoende bild, ljud, kontroller, tid och filer bakom gränssnitt som båda byggena kan använda. |

## Milstolpar och speltest

1. **Moduler på Linux – verifierat.** Generera C lokalt från tio PE32-moduler, inklusive effektmodulen `clientfx.fxd`, och bygg en Linux-ELF. ABI-testet kör exporterna i klient- och servermodulerna. Spelets vanliga start går genom motorns egen startadress.
2. **Motor till meny – verifierat.** Originalets svenska huvudmeny syns. Ett musklick på Nytt spel öppnar svårighetsvalet och Medel startar originalets lokala server och banladdning. Ett separat PipeWire-test fångade spelets stereoljud.
3. **Spelbart på Linux.** Spela från menyn till Baslägret (`grotto`), rör spelaren med normal hastighet, interagera med ett objekt och kontrollera ljud. Följ sedan banövergång och progression genom Dalen, Fästningen och Boken. Prova omstart och spelets sparande där det används. Dokumentera utfallet från faktisk spelning. Skivan listar också två flerspelarbanor som behöver egna funktionstester.
4. **Samma sekvens på PS4.** Bygg de verifierade spelmodulerna med OpenOrbis och koppla plattformsanropen till PS4. Kontrollera meny, rörelse, interaktion och ljud med DualShock 4 på fysisk konsol. Redovisa shadPS4-körningen separat.
5. **EutherPort-installation från egen skiva.** Låt spelaren välja BIN/CUE i installationsgränssnittet. Extrahera, lyft, kompilera och paketera lokalt. Jämför de genererade modulernas och spelpaketets innehåll med referensbygget innan en ren installation provas på PS4.

`data/` innehåller privat spelmedia och extraktion. `build/` innehåller bland annat lokalt genererad C-kod, omlokaliserade PE-avbilder och körfilen. Båda katalogerna ignoreras av Git. EutherPort-installern ska innehålla verktyg, recept och egen runtime. Spelaren tillför originalkoden och resurserna med sin skiva.

Lyftaren, den rena Python-avkodaren och CPU-hjälpfunktionerna utgår från NichlasEks `Dungeon_Keeper2_2_PS4`, revision `280b7328540e79b2d473397155ace27e071029a2`. DirectDraw-, OpenGL- och ljudkoden har anpassats från NichlasEks Messiah-PS4. Atlantis-profilen använder namngivna PE-exporter och egna basadresser för modulerna. Se [EXPERIMENT.md](EXPERIMENT.md) för mätvärden och aktuell körgräns.

## PS4 och shadPS4

PS4-bygget rasteriserar 3D i 960 × 720 och centrerar originalets 4:3-bild på TV:n. Menyer och filmer använder skivans resurser. Bygget behöver den extraherade skivan från Linux-steget, OpenOrbis med SDL2, Pacbrew med FFmpeg, SDL2_ttf och FreeType, samt Clang, LLD, Ninja, curl och make. Paketeringen använder Python med Pillow och systemets ttf-liberation-paket.

```sh
cmake -S . -B build/ps4 -G Ninja -DCMAKE_TOOLCHAIN_FILE=ps4/toolchain.cmake \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE='-O1 -DNDEBUG'
cmake --build build/ps4 -j4
python3 ps4/package.py build/ps4
ps4/unpack-shad.sh build/ps4/Atlantis-JVP-PS4-0.10-local.pkg build/ps4/shad-010-local
python3 ps4/shad_profile.py
shadps4 -g "$PWD/build/ps4/shad-010-local/uroot/eboot.bin"
```

För ett litet testpaket med externa resurser, kör `python3 ps4/package.py build/ps4 --external-data`. Kopiera `build/ps4/AtlantisJVP-assets-v1/` till `/data/AtlantisJVP-assets-v1/` på konsolen och installera `build/ps4/Atlantis-JVP-PS4-0.10-slim.pkg`. Koduppdateringar kan sedan återanvända den katalogen. Sparfiler och konfiguration ligger i `/data/AtlantisJVP/`. Aktuella mätningar och nästa hårdvaruprov finns i [handoffen till Neon](HANDOFF-NEON.md).

OpenOrbis kan väljas med `OO_PS4_TOOLCHAIN` och Pacbrew med CMake-variabeln `PACBREW`. Profilinstallationen väljer spelspecifika layouter i shadPS4 och lägger till Atlantis som `ATJV02001`. Den sparar en säkerhetskopia av tidigare inställningar vid ändring. Starta om emulatorn för att läsa valet. Med en separat shadPS4-användarkatalog kan du ange den som argument till `ps4/shad_profile.py`.

| Åtgärd | Handkontroll | Tangentbord eller mus i shadPS4 |
| --- | --- | --- |
| Gå | Vänster spak eller styrkors | WASD |
| Titta runt eller flytta menypekaren | Höger spak | Piltangenter, eller F7 för musstyrning |
| Flytta menypekaren långsamt | Styrkors | |
| Skjut med valt verktyg | R2 | Vänster Ctrl eller vänster musknapp |
| Zooma | L2 | Höger musknapp |
| Välj i menyn eller hoppa i spelet | Kryss | Enter eller mellanslag |
| Hoppa över film | Fyrkant | Tab |
| Föregående eller nästa verktyg | L1 eller R1 | Q eller E |
| Visa uppdrag | Triangel | O |
| Journal eller ficklampa | L3 eller R3 | J eller F |
| Pausa eller gå tillbaka | Start eller cirkel | Esc eller backsteg |

En DualShock 2 via USB-adapter behöver visas som spelkontroll i SDL på värddatorn. Spelet sparar i `/data/AtlantisJVP` på PS4.
