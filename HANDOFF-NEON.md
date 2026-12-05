# Atlantis JVP PS4 – handoff till Neon

**Repo och gren** `NichlasEk/Atlantis_JVP_PS4`, `main`. Den testade arbetskopian ligger i `/run/media/nichlas/Liteon500MB/Atlantis_JVP_PS4`. Portkoden för testpaketen 0.06–0.10, ikonen och SDL-patchen ingår i repot. Skivavbilder, lyft spelkod, externa resurser och PKG-filer ligger lokalt i de ignorerade katalogerna `data/` och `build/`.

## Vilket paket ska testas?

Titel-ID är `ATJV02001`. Slim-paketet laddar samma 1 298 resursfiler som det självständiga 0.09-paketet. De har jämförts fil för fil mot det uppackade 0.09-paketet och lästs tillbaka från konsolens FTP. Data omfattar 807 731 530 byte.

| På PS4 | Användning |
| --- | --- |
| `/data/pkg/Atlantis-JVP-PS4-0.10-slim.pkg` | Installera med konsolens vanliga paketinstallerare. |
| `/data/AtlantisJVP-assets-v1/game/` | Skivans installation, svenska menyer, banor, filmer och ljudeffekter. |
| `/data/AtlantisJVP-assets-v1/images/` | De tio omlokaliserade modulavbilder som hör till det statiska bygget. |
| `/data/AtlantisJVP-assets-v1/media/` | `Atlantis.bin` och `Atlantis.cue` för CD-ljud. |
| `/data/AtlantisJVP/` | Skrivbar konfiguration, sparfiler och `runtime.log`. Loggen skapas om vid start. |
| `/data/pkg/Atlantis-JVP-PS4-0.09-local.pkg` | Självständigt jämförelsepaket med egna resurser. |

För en koduppdatering med samma resurser räcker den nya PKG-filen. Vid ändring av lyftaren måste också modulavbilderna jämföras. Paketskriptet avbryter om befintliga externa filer avviker från byggunderlaget. Nästa resursrevision behöver då ett eget versionsnamn och en verifierad överföring.

## Bygg från den befintliga arbetskopian

```sh
cmake --build build/ps4 -j4
python3 ps4/package.py build/ps4 --external-data
ps4/unpack-shad.sh build/ps4/Atlantis-JVP-PS4-0.10-slim.pkg build/ps4/shad-neon
```

Välj en ny målkatalog vid uppackning. Paketskriptet skapar även `build/ps4/AtlantisJVP-assets-v1/`. På fysisk konsol kopieras hela katalogen till `/data/`. I shadPS4 placeras den under emulatorprofilens `shadPS4/data/`, bredvid den skrivbara katalogen `AtlantisJVP`. Starta därefter `shad-neon/uroot/eboot.bin`. Utan flaggan bygger samma skript ett självständigt paket med resurser under `/app0`.

## Kod och felsökning

- Linux kör den statiskt lyfta x86-spelkoden med native Wayland, OpenGL och PipeWire. PS4 kör samma lyfta moduler genom OpenOrbis, OSMesa och SDL VideoOut. OSMesa ritar scenen på CPU:n i 960 × 720 och centrerar den på en 1280 × 720-yta.
- `ps4/storage.c` väljer resursrot vid uppstart. En paketerad `/app0/game` har företräde. För slim ska den första raden med `[assets]` ange den externa spelkatalogen. Skrivbara grundfiler skapas bara när de saknas.
- `runtime/draw.c` översätter DirectDraw- och D3D7-anrop. `runtime/hal_sdl_gl.c` sköter rendering och presentation. `ps4/mesa-rgba-filter.patch` innehåller den optimerade texturfiltreringen. 0.10 förkastar helt skymda pixelrader före texturhämtning när Z-testets villkor medger det. Halvsynliga rader går igenom det vanliga djup- och färgtestet. DirectDraws pixelkonvertering byggs med Clangs optimering för PS4:ans Jaguar-CPU.
- För styrningen, se `ps4/pad.c`. Höger spak flyttar pekaren och styrkorset finjusterar i menyerna. I 0.09 nådde fyra fulla virtuella spakutslag omväxlande övre och undre kanten. Spelarens intermittenta uppåtrörelse vid fullt utslag nedåt behöver prövas med fysisk handkontroll.
- På fysisk PS4 gick 0.08 vidare från ”Island 1901”. Mellan bild 840 och 960 i fartygsintrot gick det 27,314 sekunder, cirka 4,4 FPS. Mätvärden från Baslägret i shadPS4 gäller en annan scen och annan hårdvara.

## Vad har provats med externa data?

Det uppackade paketet innehöll körfil, två runtime-moduler, font med licens och konsolmetadata. I en separat shadPS4-profil med en kopia av sparfilen, dess index och spelkonfigurationen skapade spelet övriga skrivbara grundfiler självt. Båda Bink-filmerna öppnades, den svenska huvudmenyn fungerade och Baslägret laddades. Sparfilens innehåll matchade fortfarande referenskopian efter laddning. Spelresurserna är byte-identiska med motsvarande filer i 0.09.

Under provet öppnades CUE-filen flera gånger utan att gamla bygget läste BIN-filen. PS4-adaptern tar nu filens längd från den öppna strömmen. Loggen visar att 155 561 280 byte CD-ljud faktiskt lästes från den externa BIN-filen. I två separata uppstartsprov gav saknade data ett fel med rätt katalog i runtime.log, och samma körfil med resurser monterade under /app0 öppnade CD-avbilden och Disney-loggan därifrån. Ljudet via TV och handkontrollen återstår för konsolprovet.

Lokala mätfiler finns under `build/ps4/check/perf010/`. `ab.py` laddar en kopia av samma sparfil, väntar tills 3D-bilden syns och räknar presenterade bilder under 24 sekunder med fast kamera. Testet använder en isolerad Wayland-session och shadPS4 med minnesgräns. Vid ny uppsättning används GLES2 för den privata kompositorn och GPU:ns rendernod. Den första starten med pixman föll vid skapandet av Vulkan-ytan.

## Resultat för levererat paket

| shadPS4, samma vy | 0.09 med inbyggda data | 0.10 slim |
| --- | ---: | ---: |
| Huvudmeny, åtta sekunder | 38,3 FPS | 59,6 FPS |
| Baslägret, 24 sekunder | 267 bilder, 11,1 FPS | 325 bilder, 13,5 FPS |

3D ökade cirka 22 procent vid oförändrad rasterstorlek. Mellanbygget med tidigt djupavslag och optimerad DirectDraw men med föregående textursampling gav 273 bilder. Den största ytterligare vinsten kom när vi återanvände samma fyra källtexlar för intilliggande bildpunkter och räknade perspektivdivisionen direkt i flyttal med enkel precision. De bilinjärt interpolerade vikterna beräknas fortfarande för varje bildpunkt. Ett separat prov med fem miljoner koordinater gav samma avrundade flyttalsresultat som tidigare beräkning i det urvalet. Jämförelsebilden för den levererade körfilen ligger i `build/ps4/check/perf010/010-cache-comparison.jpg`. Den kvarvarande dyraste funktionen i profilen är perspektivkorrigerad texturritning, följd av dimma och den allmänna linjära textursamplingen.

Den validerade PKG-filen är 55 312 384 byte (52,75 MiB). SHA-256 efter full FTP-återläsning är `3bdd668a7e23fe724bb4937e5e438eba3a123c108fb444913cdecdef7e709ba2`. Den uppackade körfilen från samma paket ligger i `build/ps4/shad-010-cache/uroot/eboot.bin`. Loggarna `pkg_ftp.log`, `assets_ftp.log`, `camp010-cache.log` och `native-final.log` ligger i mätkatalogen. Linuxbygget passerade alla åtta CTest-prov. Fysisk start och FPS för 0.10 återstår.

## Nästa hårdvaruprov

1. Installera slim-paketet och starta spelet. Kontrollera båda filmerna och flytta menypekaren från mitten hela vägen ned med höger spak. Anteckna om den vänder före kanten.
2. Starta fartygsintrot. Anteckna väntan vid ”Island 1901”, när 3D blir synligt och om ljudet hackar. Ladda sedan Baslägret och stå stilla med samma kamera i minst 30 sekunder.
3. Hämta `/data/AtlantisJVP/runtime.log` från `192.168.32.242:2121` före nästa start. Använd två hela `[cost]`-intervall med 120 av 120 3D-bilder. FPS är 120 000 dividerat med intervallets millisekunder. Raden innehåller även sammanlagd presentationstid. `[pad]` och `[cursor]` kan skilja ett spakutslag från att spelet flyttat pekaren.
4. Vid fortsatt låg 3D-prestanda, profilera samma sparfil i Baslägret. Börja med `persp_textured_triangle`, den dominerande funktionen i 0.09. Kontrollera bild, HUD, dimma och strandfiguren efter nästa renderingsändring.
