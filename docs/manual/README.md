<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

# User manual sources

> [!NOTE]
> The sources describe firmware V3. The Factory Edition is up to date; the
> maker-only parts (`<only maker>`) are still being revised, so the Maker
> Edition is not published yet. The V2 manuals are kept as
> `docs/EBCTester_V2_Manual_Factory_EN.pdf` and
> `docs/EBCTester_V2_Manual_Maker_EN.pdf`.

Both English manuals are built from one HTML source:

| Edition | Output | Content |
| --- | --- | --- |
| Factory | `docs/EBCTester_Manual_Factory_EN.pdf` | Normal user interface, compact technical reference |
| Maker | `docs/EBCTester_Manual_Maker_EN.pdf` | Maker mode and Hardware page, detailed technical reference |

Translations are available on request.

## Files

- `manual.src.html` – document shell (cover, contents) that includes the chapters from `src/`.
- `src/*.html` – chapters. Edition-specific text is wrapped in `<only factory>…</only>` or
  `<only maker>…</only>`. Chapters are `<h2 class="chapter">`, sections `<h3>`; numbering and the
  table of contents are generated. Cross references are written as `<a href="#ref:Heading text">`.
- `manual.css` – print layout (A4, WeasyPrint).
- `build.py` – builds both PDFs into `docs/`.
- `tools/fixture.py`, `tools/shots.py` – recreate the screenshots in `docs/images/manual/` from the
  real web assets of EBCTester and ESP32 Engine with simulated device data. Batteries, plans and test
  runs are read from a copy of a real EBCTester database (read only; serial numbers are shortened).
  They never access hardware.

## Build

```powershell
pip install weasyprint playwright pillow
python -m playwright install chromium
python docs\manual\tools\shots.py <engine-dir> <ebc_a20.db>   # only when the web UI changed
python docs\manual\build.py [output-dir] [factory|maker]
```
