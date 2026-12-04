# Farled ECS – OpenCPN med arbetsplatsgränssnitt

Farled ECS är en gaffling (fork) av [OpenCPN](https://opencpn.org) med ett
gränssnitt byggt efter den arbetsplatslogik som beskrivs i användarmanualen för
en typgodkänd ECDIS: verktygsrad med statusfält överst, funktionstabeller till
höger och en larmlist under sjökortet.

**Farled är inte typgodkänt. Det ersätter inte ECDIS, officiella sjökort eller
traditionell navigering.** Licens: GPL v2 eller senare, som OpenCPN.

## Det här är nytt jämfört med OpenCPN

| Del | Vad den gör |
|---|---|
| Verktygsrad (överst) | Vy I–IV, område med ▲▼ och snabbval, vektortid ▲▼, markörposition (klicka = linjal från fartyget med bäring, motbäring, avstånd och tid), NAV/FRI, dag/skymning/natt, norr/kurs/stäv upp, visningsklass BAS/STD/ALLT, flikar NAV · SENS · AIS · LARM och MOB |
| Funktionstabell (höger) | Eget fartyg (källa, position, kurs och fart över grund, stäv). **NAV**: precisionsinstrument med sidoavvikelse i meter, aktuell och nästa benkurs, nästa waypoint, avstånd/tid till girpunkt, kvar av rutten och ETA. Vid MOB: bäring, avstånd och tid till MOB. **SENS**: status för position, kurs, stäv, missvisning och AIS samt larmgränser. **AIS**: mål sorterade på avstånd med CPA/TCPA, farliga mål i rött, klick centrerar kortet på målet. **LARM**: larmlistan |
| Larmlist (under kortet) | Visas när ett larm är aktivt: tid, nivå, nummer, namn och detalj, blinkar och ljuder tills **KVITTERA** trycks |
| Larm | 1051 Position saknas · 1071 Kursgivare saknas · 1100 Farligt mål (OpenCPN:s CPA/TCPA-gränser) · 1110 Förlorat mål · 2010 Girpunkt · 2040 XTE-gräns · 2060 Kursavvikelse · 4010 AIS tyst. Kvitterade larm sänks till nivå 7/8/10 tills orsaken är borta, som i manualens larmtabell |
| Titelrad | "Farled ECS", aktiv rutt eller MAN ÖVERBORD |
| Färger | Egen palett för dag, skymning och natt som följer OpenCPN:s färgschema |

## Tangenter

| Tangent | Funktion |
|---|---|
| Home | Tillbaka till fartyget (NAV) |
| PgUp / PgDn | Större / mindre område |
| End | Dag → skymning → natt |
| F1 | Växla vy I–IV · Shift+F1…F4 sparar vyn (eller högerklicka på vyknappen) |
| F2 / F3 / F4 | Visningsklass bas / standard / allt |
| F5, Ctrl+A | AIS-mål av/på |
| F6, Pause | Kartfråga vid markören |
| F11 | Funktionstabellen av/på |
| F12 | Kvittera larm |

OpenCPN:s egna kommandon finns kvar i menyerna; MOB ligger också i verktygsraden.

## Inställningar

Larmgränserna sparas i `opencpn.conf` (Windows: `C:\ProgramData\opencpn\opencpn.ini`)
under `[Settings/Farled]`:

```
XteLimitMeters=50        ; 0 = av
CourseLimitDegrees=0     ; 0 = av
WheelOverSeconds=30      ; girpunktslarm så här långt före waypointen
LostTargetRangeNM=3
AisTimeoutSeconds=180
```

CPA- och TCPA-gränserna för farliga mål ställs i OpenCPN: *Inställningar → AIS-mål*.

## Bygga Windows-installationen

Gafflingen innehåller ett GitHub Actions-arbetsflöde, `.github/workflows/farled-windows.yml`,
som bygger en Windows x64-installation (`Farled-ECS_..._setup_x64.exe`) vid varje push.

1. Gaffla https://github.com/OpenCPN/OpenCPN till ditt GitHub-konto.
2. Klona din gaffel, lägg på ändringarna och pusha:
   ```
   git clone https://github.com/<ditt-konto>/OpenCPN.git
   cd OpenCPN
   git checkout -b farled c9b29948   # OpenCPN-versionen ändringarna gjordes mot
   git am farled-ecs.patch
   git push -u origin farled
   ```
3. Öppna fliken **Actions** i din gaffel. Första bygget tar ungefär en timme.
   Installationen ligger under **Artifacts** när körningen är klar.

Bygga själv i Visual Studio 2022: kör `ci\windows-x64.bat` från en
*x64 Native Tools Command Prompt*. Linux: vanliga OpenCPN-instruktioner.

## Testa utan båt

`tools/farled_sim.py` är en testsändare (Python 3) med eget fartyg från Göteborgs
hamn mot Vinga och tre påhittade AIS-mål, varav ett på kollisionskurs:

```
python tools\farled_sim.py 4001
```

Lägg till en anslutning i Farled: *Inställningar → Anslutningar → Nätverk, TCP,
127.0.0.1, port 4001*. För riktig data: samma sak med `192.168.0.223` port `4001`.

## Ändrade filer i OpenCPN

Farled ligger i egna filer (`gui/src/farled_ui.cpp`, `gui/src/farled_alarms.cpp`,
`gui/include/gui/farled*.h`) och kopplas in med några få rader i `ocpn_app.cpp`,
`ocpn_frame.cpp` och `chcanv.cpp`. Det gör det lätt att flytta ändringarna till
nyare OpenCPN-versioner. Enhetstester: `test/farled_alarms_tests.cpp`.
