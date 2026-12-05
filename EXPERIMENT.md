# Linux, första statiska bygget (2026-12-05)

**Indata.** Svensk skiva med volymnamn `ATLANTIS`. BIN-filen är 485 448 096 byte med SHA-256 `7f1fec912157c2f22c70a83557c246eea50f22965d68b909ead15f4169b2107d`. Unshield 1.6.2 extraherade InstallShield-grupperna. Gruppen `Atlantis` innehåller 1 282 filer. `runme.bat`, `autoexec.cfg` och `myproj/Worlds/levels.txt` ligger till grund för valet av motor, resursrot och Baslägret som första speltest.

**Statisk lyftning.** Motorn behåller sin bildbas. Tre DLL:er vill alla använda samma ursprungsbas, så profilen tilldelar dem olika adresser och applicerar PE-omlokaliseringarna. Med ren Python-avkodare hittade lyftaren 12 377 funktionsstarter, 628 536 instruktioner och 220 hopptabeller. Clang kompilerade de 64 genererade C-enheterna och dispatch-tabellen till en x86-64-ELF. Lyftaren rapporterade 106 förekomster där kodgeneratorn saknar stöd eller rapporterar avkodningsfel. Antalet bygger på statisk kodupptäckt och säger inget om hur ofta spelaren skulle nå adresserna.

| Modul | Gästbas | Observerat i Linux-testet |
| --- | --- | --- |
| lithtech.exe | 0x00400000 | Start på 0x004b26f7. CRT anropar GetVersion och sedan HeapCreate. |
| client.dll | 0x01000000 | Version 2. Båda callback-adresserna finns i den omkompilerade funktionstabellen. |
| cshell.dll | 0x02000000 | Version 2. Båda callback-adresserna finns i den omkompilerade funktionstabellen. |
| object.lto | 0x03000000 | Version 2. Båda callback-adresserna finns i den omkompilerade funktionstabellen. |

**Körgräns.** `ctest --test-dir build -V` passerade. Testet kör sex exporter, kontrollerar stackbalansen och slår upp de sex returnerade callback-adresserna. Själva callback-funktionerna och DLL-initieringen återstår att köra. `build/atlantis-host --startup` kör separat från motorns startpunkt. Med Win32-versionssvaret NT 5.0 build 2195 är första saknade import `KERNEL32.dll!HeapCreate` med returadress `0x004b35e0`. Kompatibilitetsversionen är ett valt testvärde. Nästa experiment är att följa motorns heap-anrop, ge dem giltiga adresser i gästminnet och registrera hur långt starten då når. Inga bildrutor, ljud eller spelmoment har verifierats. PS4-bygget återstår.

## Från motorstart till interaktiv meny på Linux

Profilen omfattar nu nio PE32-moduler. Med renderare, lokal server och resurs-DLL:er hittade lyftaren 17 138 funktioner, 959 828 instruktioner och 398 hopptabeller. Den lokala Linux-körfilen startar originalets LithTech-motor, initierar renderaren och laddar cshell.dll. Originalets bildmaterial, texter och knapphändelser driver menyn. I detta första menytest saknades ännu Bink-uppspelning.

Hyprland identifierade spelfönstret som native Wayland. I en separat Wayland-session kördes den optimerade värden med originalmenyn i 800 × 600. Mellan presentation 120 och 1 200 gick 21,605 sekunder, motsvarande 50,0 presentationer per sekund i medeltal. Det är en mätning av menyn. En inspelning kopplad direkt till spelets båda PipeWire-utgångar gav 88 200 stereoramar vid 44,1 kHz, med topp 6 517 i 16-bitars PCM och RMS 229.

Ett Wayland-musklick på Nytt spel öppnade Lätt, Medel och Svårt. Medel startade den lokala servern, laddade object.lto och öppnade intro.dat, modeller, ljud och himmelstexturer. Vid den första körningen skrev renderaren ett mipsteg med bredd 128 till en delad yta med pitch 64 byte. Testet användes för att ge varje textur en egen kedja med successivt halverade dimensioner.

Med separata mipytor gick upprepade starter förbi samma texturer och visade den svenska uppdragsbeskrivningen. Ett klick på Fortsätt spela visade introduktionens fartyg, vatten och isklippor. Motorn öppnade radiodialogen och skapade en lokal intro.sav. Mellan presentation 480 och 1 800 i en av de optimerade körningarna gick 22,019 sekunder, i medeltal 59,9 presentationer per sekund. Den mätningen avser den här delen av introduktionen på Wayland med llvmpipe. Spelarstyrning, återläsning av sparfilen och övergång till Baslägret återstår att verifiera.

Slutbygget kördes även på det vanliga Hyprland-skrivbordet. Kompositören rapporterade `xwayland=false` för atlantis-host. Den logiska bilden 800 × 600 fick behålla sitt bildförhållande i en ruta på 392 × 422. Mellan presentation 120 och 240 gick 2,000 sekunder i huvudmenyn. En separat upprepning av Nytt spel, Medel och Fortsätt spela nådde åter fartyget och avslutades med kod 0 vid den valda gränsen på 840 presentationer.

## Bink-filmer i Linux-versionen

LithTech laddar Bink genom de exporter som originalmotorn efterfrågar från binkw32.dll. Linux använder FFmpeg för att avkoda skivans Bink-video och ljud. Bilden skrivs till den DirectDraw-yta som motorn låser. Ljudet mixas med spelets övriga ljud i samma PipeWire-utgång.

Vid vanlig start i ett Wayland-fönster visades DI_Logo följt av AtlantisIntro. Originalmotorns slutkontroll stängde filmerna efter bild 268 av 270 respektive 2 356 av 2 358 och öppnade sedan den svenska huvudmenyn. I en separat körning hoppade två mellanslag i Wayland-fönstret över loggan vid bild 40 och introt vid bild 47. Huvudmenyn öppnades även den vägen. En bild från fönstret matchade introfilmens bild vid 8,92 sekunder. En separat tresekundersinspelning från spelets egna PipeWire-portar gav 132 300 stereoramar vid 44,1 kHz. I den mittersta sekunden var korrelationen med det avkodade originalljudet över 0,9998 i båda kanalerna.

CTest kör också alla fyra skivfilmerna genom samma Bink-anrop. Testet avkodar varje bildruta, kontrollerar att bild och ljud varierar och provar sökning till mitten samt paus och återupptagning.

| Film | Avkodade bildrutor | Ljud på skivan |
| --- | ---: | --- |
| DI_Logo.bik | 270 | 22 050 Hz mono |
| AtlantisIntro.bik | 2 358 | 44 100 Hz stereo |
| atlantis trailer.bik | 3 000 | 44 100 Hz stereo |
| credit_list.bik | 1 951 | 44 100 Hz stereo |

## Stopp vid övergången från fartyget till Baslägret

I spelarens terminal avslutades Linux-körningen efter cirka fyra minuter med `Unimplemented import KERNEL32.dll!FreeLibrary, caller return address 0x02060228`. Reprisen gick från Nytt spel på Medel via fartyget till samma anrop. Klienten försökte frigöra ett nollhandtag. Rutinen ger nu ett felvärde tillbaka till spelkoden, som kan fortsätta. Laddade DLL:er har referensräkning, avslutsanrop och ny initiering vid omladdning.

Efter den första rättningen öppnade spelet grotto.dat och den svenska uppdragsbeskrivningen. När Fortsätt spela valdes nåddes nästa saknade import, `GetPrivateProfileStringA` vid returadress `0x020730b4`. Linux-porten kan nu läsa och skriva spelets INI-baserade sparregister. Ett nytt fullständigt test gick genom båda anropen och visade Baslägrets 3D-vy. Motorn registrerade posten grotto.sav i atl_save.ini, skrev en sparfil på 23 781 byte och startade lägrets radiodialog. Testet använde en separat kopia av spelkatalogen. Spelarens intro.sav hade samma SHA-256 före och efter körningen.

Alla sju CTest-tester passerade i både standardbygget och det optimerade bygget, inklusive regressionstesterna för modulernas livscykel och sparregistret. Testet av banövergången omfattade starten av Baslägret. Uppdragets fortsatta spelmoment och återläsning av sparfilen återstår att verifiera.

## Rörelse i Baslägret med Wayland-tangentbord

LithTech binder rörelse till objektnamnen i autoexec.cfg. Exempelvis söker spelet efter `Up Arrow`, medan SDL rapporterar `Up`. DirectInput-adaptern rapporterar nu originalets namn på piltangenterna, Numpad 0, PgUp och PgDn. Vid direkt avläsning av tangentbord och mus använder den också de bytepositioner som spelet har valt med SetDataFormat.

Det optimerade bygget laddade grotto.sav genom den svenska laddningsmenyn i en separat installation. Efter Fortsätt spela hölls varje pil ned i 0,75 sekunder med ett Wayland-tangentbord. Fem skärmbilder från samma körning visar utgångsvyn, förflyttning fram till tälten, förflyttning tillbaka, ett steg i sidled åt vänster och förflyttning tillbaka åt höger. Spelet öppnade också fotstegsljuden för snö. Alla sju CTest-tester passerade i både standardbygget och det optimerade bygget.

## Musstyrd kamera i Baslägret

I den tidigare körningen kunde samma upprepade musrörelse först vrida kameran och sedan lämna vyn stilla. Spelet beräknar musaxlarnas hastighet med tiden sedan sin senaste DirectInput-avläsning. Linux-porten gav tidigare händelser tid från SDL:s start och motoranropet GetTickCount tid från systemets monotona klocka. Nu får händelsen tid från samma klocka som motorn när porten tar emot den. När spelet döljer pekaren aktiveras SDL:s relativa musläge. När menyn visas eller fönstret tappar fokus släpps pekaren.

Testet laddade en separat grotto.sav genom originalmenyn i ett native Wayland-fönster. Med spelaren stilla gav 200 relativa musrörelser om 15 enheter åt höger tillsammans 722,7 graders vridning. Samma serie åt vänster gav 722,7 grader tillbaka. Vinkeln beräknades från spelkamerans rotation under körningen. Vertikal musrörelse visade klippkanten ovanför spelaren och marken nedanför. Esc öppnade pausmenyn och ett klick på Fortsätt återgick till samma vy. De sju CTest-testerna passerade i båda Linux-byggena.

## Radioporträttet på fartyget och upplockning i Baslägret

I 800×600-vyn ritar originalet nederpanelen, lamporna, siktet och porträttet med DirectDraw efter 3D-scenen. Linux-porten kopierade tidigare dessa ytor till en minnesbuffert som den hoppade över vid presentation av 3D. Nu ritas rektanglarna på renderingsmålet med spelets färgnyckel. En körning från Nytt spel på Medel i native Wayland visade hur porträttet växlar ansiktsuttryck under radiodialogen på fartyget och sedan försvinner medan panelen ligger kvar. En skärmbild från det optimerade bygget finns lokalt i `build/effects/verified-intro-26.png`.

Det tidigare nollanropet gick att upprepa genom att använda grundverktyget i Baslägret. Returadressen var `0x040535fc`. Renderaren hade nyss laddat en textur via `IDirect3DDevice7::Load`. Porten hade placerat metoden på plats 42 i den virtuella metodtabellen. Originalet använder plats 43. Den tidigare hanteraren tog bort tre argument från gäststacken där anroparen hade lagt sex. Med rätt metod och stackhantering fungerar upprepade skott. Skivans `clientfx.fxd` ingår nu också i den statiska rekompileringen. Profilen omfattar tio moduler, 18 471 identifierade funktionsingångar och 451 hopptabeller.

Miles behåller programmets användardata när ett ljudhandtag initieras igen. LithTech använder fält 2 för att lämna tillbaka en använd kanal till listan över lediga kanaler. När porten nollställde fältet kunde ljudeffekterna tystna medan CD-musiken fortsatte. En 15 sekunder lång stereoinspelning från spelets egna PipeWire-portar efter drygt en minuts körning matchade alla fyra snöfotstegen från skivan.

För att upprepa kristalltestet flyttades enbart energikristallens startpunkt i en separat kopia av grotto.sav till strax höger om spelaren. Via vanlig spelinput avfyrades grundverktyget, spelaren gick över kristallen och fortsatte framåt. Spelet startade `pickup.wav` och fortsatte rendera. Ljudet matchade skivans fil 2,68 sekunder in i PipeWire-inspelningen, med korrelation 0,586. Testet avser objektet ENERGY. Spelarens exakta föremål vid det ursprungliga stoppet är okänt. Alla sju CTest-tester passerade i både standardbygget och det optimerade bygget.

## Snörök på fartyget och dimma i Baslägret

I fartygsintrot ritades rökpartiklarna med alfablendning, men utan bunden textur. En enskild partikel täckte 406 bildpunkter i bredd i en 800×600-bild. DirectDraw-adaptern rapporterade bara RGB-format. Den hanterar nu DXT1, DXT3 och DXT5, inklusive blockens radstorlek, mindre mipnivåer och alfavärden. Vid ett nytt test band motorn två 256×256-texturer för partiklarna. De avkodade texturerna innehöll 65 respektive 135 olika alfavärden och båda hade genomskinliga hörn. För landskapsdimman skickar porten också vidare den synlighet som LithTech redan har beräknat per hörn till OpenGL.

Två körningar från Nytt spel på Medel i native Wayland visade hur röken tonade ut kring skorstenen och hur klipporna försvann mjukt i dimman. Den lokala jämförelsebilden i `build/fog/compare.jpg` visar föregående bygge överst och det rättade underst. Baslägret laddades separat från en kopia av sparfilen och provades med rörelse och HUD. Alla åtta CTest-tester passerade i båda Linux-byggena. Det nya DXT-testet kontrollerar färg- och alfaavkodning samt kanterna på en textur vars mått inte är delbara med fyra.

## PS4 i shadPS4, 720 linjer och uppdragsmenyn

OpenOrbis-bygget kör de tio statiskt lyfta modulerna. I shadPS4 startade skivans två Bink-filmer, den svenska menyn och 3D-introt. I 0.02 ritade OSMesa i 640 × 480. I 0.04 visar presentationsloggen en logisk spelyta på 800 × 600 och en rasteriserad bild på 960 × 720. Paketets titel-ID är ATJV02001. SDL mixar ljud i en separat tråd. PS4-drivrutinen skickar ett ljudblock per anrop och har fått den extra tömningen mellan block borttagen. Både före och efter ändringen gick 99 korta ljudavsnitt i den första Bink-filmen att matcha mot skivljudet. Inspelningarna räcker inte för att avgöra om hackandet är borta i spel.

I originalets Windows-körfil under Wine omges den gula uppdragstexten av en svart panel. Före rättningen visades förra bilden bakom texten i shadPS4. DirectDraw-adaptern ignorerade Blt med DDBLT_COLORFILL och läste flaggan för färgnyckel från fel argument. Efter rättningen visar samma uppdrag i shadPS4 den svarta panelen och läsbar text. Bilderna finns i `build/ps4/check/objectives003.png` och `build/ps4/check/help-now.png`. Samtliga åtta Linux-tester passerade.

I det isolerade shadPS4-fönstret gick Tab via den emulerade handkontrollen och stängde filmerna vid bild 8 av 270 och 17 av 2358. Piltangenterna flyttade menypekaren. Enter valde Nytt spel och vänster Ctrl aktiverade valet i svårighetsmenyn. Testet använde virtuella tangentbordshändelser på Wayland. Fysisk konsol och fysisk DualShock 2 återstår.

En andra körning laddade Baslägrets sparfil från huvudmenyn i paket 0.04. Samma hjälpsida som i felrapporten fick en svart textyta och en separat knapp för Fortsätt spela. Bilden finns i `build/ps4/check/help-verified-baslagret.png`. I spel hölls vänster Ctrl nere två gånger. Spelmixen startade både grundverktygets skott och träffljudet upprepade gånger. De matchade skivans `basetool_exp.wav` och `basetool_impact.wav` i emulatorns stereoutgång med korrelation 0,97 respektive 0,83.

Originalets intro.dat och den uppackade PS4-banfilen är byte-identiska. De två Enemy-objekten i originalets intro.sav under Wine och i motsvarande autosparning i shadPS4 låg vid samma startområden. Höjderna skilde cirka två respektive fyra världenheter vid dessa sparögonblick. Det är fortfarande oklart vilken modell som syns i vattenpassagen och var den befinner sig just då.

## Figuren på högra stranden och ljudet i 0.05

Från fartygets däck går det att följa den andra Enemy-figuren runt svängen på RightBankPath. Vi jämförde figurens position under förflyttningen med banans isavsats och vattenplan. Windows-originalet under Wine och porten i 480 linjer klarade svängen. I shadPS4 i 720 linjer hamnade figurens fötter på vattenytan vid y = −982. Originalmotorn gjorde en fysikuppdatering per renderad bild. Nu delas långa bildintervall upp i mindre fysiksteg under pågående lokalt spel. När figuren stannade i 0.05 var positionen (−959, −823, −6271), nära originalets (−960, −824, −6275). Fötterna låg cirka 144 spelenheter över vattenytan. Gångvägarna finns i [jämförelsebilden](build/ps4/check/hogra-stranden-005.png).

I en PipeWire-inspelning av samma 14,55 sekunder av Disney-loggan gav paket 0.04 64 ljudluckor på minst 5 ms, sammanlagt 1,78 sekunder. Det uppackade paketet 0.05 hade noll sådana luckor och passagen tog 14,54 sekunder. Bink-avkodningen följer nu ljudklockan när bildvisningen halkar efter. Ett separat 12-sekundersprov från båtens spelmix gav också noll luckor på minst 5 ms.

PS4-bygget beräknar texturfärgens fyra kanaler parallellt och återanvänder sökvägar för skrivskyddade skivfiler. Mellan öppningen av intro.dat och skrivningen av intro.sav sjönk antalet katalogöppningar från 3 789 till 811. I Baslägret med samma sparfil, kamera och 960 × 720 renderade pixlar gick de sista åtta sekunderna i respektive mätning från 67 till 70 presenterade bilder, alltså ungefär 8,4 till 8,8 FPS i shadPS4.

Paketets SHA-256 är `db635733118b58501ebce8420231e0164ed0faca3f115261c24f718bfa67bcab`. Det uppackade paketet startade i shadPS4. Linux-bygget passerade åtta CTest-tester och öppnade båda Bink-filmerna och svenska huvudmenyn i ett native Wayland-fönster med RTX 4090 och PipeWire. Ett separat försök med mjukvarurendering i en isolerad testsession kraschade i Mesa vid första bildväxlingen. Fysisk PS4 återstår.
