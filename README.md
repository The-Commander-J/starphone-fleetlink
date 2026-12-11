# StarPhone Fleet Link

Flotten- und Crewmanagement als App für die Starfield-Mod [StarPhone Pro Max](https://www.nexusmods.com/starfield/mods/18959),
gedacht für die Zusammenarbeit mit **Fleet Commander** von korodic (Begleitschiffe, Crew auf Schiffe verteilen).

> Stand 0.1.0: Grundgerüst und Taktikkarte. Alles, was nur Fleet Commander kann (Distanz, Direktive, GRV Sprung,
> Crew zuteilen, Pilot einsetzen, Entlassen), ist in `StarPhoneFleetLink.ini` noch leer. Die App zeigt dann
> „Noch nicht eingerichtet“. Die Zeilen werden eingetragen, sobald die Funktionen von Fleet Commander im Spiel
> ermittelt sind.

## Seiten

- **Startseite** mit drei Kacheln: *Taktikkarte* (auf Planeten ausgegraut), *Flotte* (Hülle, Schild und Direktive jedes
  Schiffs), *Crewboard* (Crew ohne Schiff, Schiffe ohne Pilot). Darunter *Optionen*.
- **Taktikkarte**: alle Schiffe, Stationen und Fracht um dein Schiff in Echtzeit, in deinem Schiffsrahmen (oben ist
  vorne). Grün = Flotte, Blau = neutral, Rot = feindlich. Höhe über / unter dir als Linie zur Ebene (gefülltes
  Symbol darüber, hohles darunter). Gestrichelte Pfeile zeigen, wer wen angreift. Blinkendes Warndreieck, wenn die
  Schilde eines Begleitschiffs ausgefallen sind.
  - ↑↓ wählt dein Schiff und die Begleitschiffe, ←→ alle anderen Ziele (im Uhrzeigersinn).
  - Enter auf einem Feind: **Angriffsbefehl** für die ganze Flotte oder ein einzelnes Schiff (`StartCombat`).
    Neutrale Ziele nur mit *Sicherheitsprotokolle deaktivieren* (rotes Menü, Hinweis auf Kopfgeld).
  - Enter auf einem Begleitschiff: Distanz und Direktive (←→), Inventar, GRV Sprung.
  - Fracht: Inhalt, Gewicht und Wert.
- **Flotte**: Heimatschiff, Begleitschiffe und weitere Schiffe mit deiner Crew, mit Pilot, Crew und Zustand.
  Im Detailfeld steht oben das Bild des Schiffs: anwählen, Enter öffnet ein Album der Fotos aus der Kamera des
  Handys (vorne „Kein Bild“), Enter auf einem Bild zeigt es groß (←→ blättert), Enter übernimmt es (pro Charakter
  gespeichert).
  Darunter Distanz und Direktive. Den GRV Sprung gibt es nur auf der Taktikkarte. ← vom Bild führt zurück zur Liste.
  Ein Schiffsinventar gibt es vorerst nicht (Schiffe sind im Spiel keine Akteure).
- **Crewboard**: Spalte *Crew* (ohne Schiff), dann jedes Schiff. Nach Rolle gegliedert (Piloten, Waffen, Schilde,
  Technik, Weitere), Piloten grün, „Pilot fehlt“ gelb, „+ n frei“ zum direkten Besetzen. Enter auf einem
  Crewmitglied: stationieren / vom Schiff nehmen, Als Pilot einsetzen, Fähigkeiten (Sterne), Entlassen.
- **Optionen**: Sprache, Sicherheitsprotokolle deaktivieren, Alle Namen auf der Karte, Frachtinhalt anzeigen,
  Schildwarnung. Auch über *Einstellungen > App-Einstellungen* des Handys.

Das Handy gibt Apps nur sechs Tasten weiter (↑ ↓ ← → Enter Rücktaste). Alle Namen auf der Karte zeigt deshalb die
Option, oder am PC gedrückt gehaltenes **Strg**.

## Befehle: `Data\SFSE\Plugins\StarPhoneFleetLink.ini`

Wird beim ersten Start geschrieben. Jeder Befehl ist eine Konsolenzeile wie in Squad Link:
`{id}` = Schiff bzw. Crewmitglied, `{target}` = Ziel, `{ship}` = Zielschiff, `{value}` = Distanz in Metern bzw.
Direktive (0 Jump at shields down, 1 Jump at hull breach, 2 No retreat). Mehrere Zeilen mit ` | `,
Alternativen mit ` || `, `{quest:EditorID}` und `{global:EditorID}` werden aufgelöst.

`[status]`: `shield_av` (Schildwert eines Schiffs) und `stations` (Wörter in Stationsnamen).

## Was das Plugin im Spiel liest (erster Stand, im Spiel zu prüfen)

- Kontakte: die Referenzen in der Zelle deines Schiffs. Akteure sind Schiffe, Behälter sind Fracht. Planeten werden
  noch nicht gefunden; das Log nennt, was sonst im All liegt.
- Feindlich: wer dein Schiff oder ein Begleitschiff angreift (Ziel aus der KI des Schiffs).
- Flotte: Schiffe mit angeheuerter Crew als Pilot, das Heimatschiff und Schiffe mit deiner Crew in der Crewliste.
- Crew: Mitglieder der CurrentCrewFaction, Fähigkeiten aus ihren Perks mit Rang.

Alles steht in `Documents\My Games\Starfield\SFSE\Logs\StarPhoneFleetLink.log`.

## Bauen

GitHub Actions (`.github/workflows/build.yml`) baut mit xmake und MSVC auf Windows, führt `FleetTest` aus und lädt
die Testbilder hoch. Lokal: `xmake build StarPhoneFleetLink`, Tests mit `xmake build FleetTest` und
`xmake run FleetTest <Ordner> [Schriftdatei]`.

Der Kern in `src/core` kommt ohne Spiel- und Windows-Header aus; `src/plugin.cpp` verbindet ihn mit Handy und Spiel.
