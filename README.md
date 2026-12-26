# StarPhone Arcade, Testbuild

Handheld-Titel (Game Boy, Game Boy Color, Game Boy Advance) auf dem StarPhone Pro Max (Starfield). Eigenständiger
Versuch auf diesem Zweig, unabhängig von Fleet Link.

- `src/engine.*` ein Titel in mGBA (`lib/mgba`, statisch gelinkt)
- `src/app.*` Liste, Ablauf, Bild, Tastenhilfe, Messung
- `src/win/` Tastatur, Controller (XInput) und Ton (waveOut)
- `test/` App mit nachgebautem Telefon und echten Titeln

Eigene Titel (`.gb`, `.gbc`, `.gba`) kommen nach `Data\SFSE\Plugins\StarPhoneArcade\Titles`. Der Speicher der Module liegt
daneben in `Memory`. Messwerte: `Dokumente\My Games\Starfield\SFSE\Logs\StarPhoneArcade.log`.

| | Tastatur | Controller |
|---|---|---|
| Richtung | Pfeiltasten oder WASD | Steuerkreuz |
| A / B | Enter oder K / Leertaste oder J | A / B |
| Start / Select | Tab / X | Y / X |
| L / R | Q / E | LB / RB |
| Zurück zur Liste | Rücktaste | LT |

Benötigt SFSE, Address Library und StarPhone Pro Max. Lizenzen: `assets/LICENSES.txt`.
