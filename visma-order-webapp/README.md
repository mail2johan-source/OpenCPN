# Orderhantering för Visma Administration 2000

En webbapp för att **skapa nya ordrar** och **ändra befintliga ordrar** i Visma
Administration 2000. Du söker fram en order i listan, ändrar huvud och rader
och sparar, eller klickar *Ny order*. Kund- och artikelnummer får
autokomplettering, och tomma fält för benämning och pris fylls i från artikeln.

![Skärmbild](docs-screenshot.png)

## Så hänger det ihop

```
Webbläsare ──HTTP/JSON──▶ FastAPI (app/main.py) ──▶ OrderBackend
                                                       ├─ MockBackend  (JSON-fil, för test/demo)
                                                       └─ AdkBackend   (Visma ADK via pythonnet, Windows)
```

Visma Administration 2000 har inget webb-API. Den officiella vägen in är
**Visma ADK** (Administration Development Kit), ett Windows-bibliotek som läser
och skriver direkt i företagets databas. Servern måste därför köras på en
Windows-dator som har Visma Administration installerat och når företagets
datamapp. Användarna når sedan appen i webbläsaren från andra datorer.

## Kom igång utan Visma (demoläge)

```bash
pip install -r requirements.txt
uvicorn app.main:app --port 8000
```

Öppna http://localhost:8000. Ordrarna sparas i `mock-data.json`, med några
exempelkunder och exempelartiklar.

## Koppla till Visma Administration 2000

1. Se till att du har licens för ADK/integration och att ADK är installerat
   (`Adk.dll` och .NET-wrappern `AdkNetWrapper.dll`, normalt i Vismas
   programmapp).
2. På Windows-servern: installera Python 3.10+ och sedan
   `pip install -r requirements.txt pythonnet`.
3. Ställ in miljövariablerna och starta servern med **en** worker (ADK är
   inte trådsäkert):

```bat
set ORDER_BACKEND=adk
set ADK_DLL_PATH=C:\Program Files (x86)\SPCS\SPCS Administration\AdkNetWrapper.dll
set ADK_SYSTEM_PATH=C:\ProgramData\SPCS\SPCS Administration\Gemensamma filer
set ADK_COMPANY_PATH=C:\ProgramData\SPCS\SPCS Administration\Företag\Ftg1
set APP_USERNAME=kontor
set APP_PASSWORD=byt-till-ett-starkt-lösenord
uvicorn app.main:app --host 0.0.0.0 --port 8000 --workers 1
```

Sökvägarna ovan är exempel. Använd dem som gäller för din installation.

**Testa först mot en kopia av företaget.** ADK-kopplingen är skriven efter
ADK:s API men har inte kunnat provköras mot en riktig Visma-installation.
Tabell- och fältnamnen (t.ex. `ADK_OOI_HEAD_CUSTOMER_NUMBER`) finns samlade i
`app/backends/adk_fields.py`. Appen kontrollerar vid start att alla namn finns
i din ADK-version och talar om vilka som saknas. Jämför med `Adk.h` i din
installation och justera filen vid behov. Hanteringen av datum
(heltal ÅÅÅÅMMDD) och av orderrader (`AdkCreateDataRow`/`AdkSetData`) är de
delar som mest troligt behöver justeras.

## Inställningar

| Variabel | Betydelse |
|---|---|
| `ORDER_BACKEND` | `mock` (standard) eller `adk` |
| `MOCK_DATA_FILE` | JSON-fil för demoläget (standard `mock-data.json`) |
| `ADK_DLL_PATH`, `ADK_SYSTEM_PATH`, `ADK_COMPANY_PATH` | Sökvägar för ADK-läget |
| `APP_USERNAME`, `APP_PASSWORD` | Slår på inloggning (HTTP Basic). Ska alltid vara satta när appen nås från nätverket. Kör då också HTTPS framför appen, t.ex. via IIS eller Caddy. |

## API

| Metod | Sökväg | |
|---|---|---|
| GET | `/api/orders?q=` | Lista och sök ordrar |
| GET | `/api/orders/{nr}` | Hämta en order med rader |
| POST | `/api/orders` | Skapa order. Visma tilldelar ordernumret. |
| PUT | `/api/orders/{nr}` | Ändra order. Alla rader ersätts med de som skickas. |
| GET | `/api/customers?q=`, `/api/articles?q=` | Uppslag |

Interaktiv dokumentation finns på `/docs`.

## Tester

```bash
pip install pytest httpx
python -m pytest
```
