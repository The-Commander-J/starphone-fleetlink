# StarPhone Browser (NetView), Testbuild

Webseiten auf dem StarPhone Pro Max (Starfield). Eigenständiger Versuch auf diesem Zweig, unabhängig von Fleet Link.

- `src/` SFSE-Plugin: App auf dem Telefon, Zeiger, Tasten, Messung
- `host/` `NetViewHost.exe`: unsichtbare Seite in WebView2, liefert ihr Bild über gemeinsamen Speicher (`src/shared/link.h`)
- `test/` App mit nachgebautem Telefon und echtem Host

Zwei Wege für das Bild: Weg 1 `Windows.Graphics.Capture`, Weg 2 Screencast des Browsers (JPEG). Messwerte stehen in
`Dokumente\My Games\Starfield\SFSE\Logs\StarPhoneBrowser.log`.

Benötigt SFSE, Address Library, StarPhone Pro Max und die WebView2-Laufzeit von Microsoft (bei Windows 11 dabei).
