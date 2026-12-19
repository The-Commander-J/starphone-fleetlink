# StarPhone Fleet Link

Flotten- und Crewmanagement als App für die Starfield-Mod [StarPhone Pro Max](https://www.nexusmods.com/starfield/mods/18959),
gedacht für die Zusammenarbeit mit **Fleet Commander** von korodic (Begleitschiffe, Crew auf Schiffe verteilen).

> Stand 0.1.0: Taktikkarte, Flotte und Crewboard. Die Befehle für Fleet Commander (Distanz, Direktive, GRV Sprung,
> Crew zuteilen, Pilot einsetzen, Feuern) rufen die Funktionen seines Skripts auf, wie sein Terminal es tut. Sie
> sind im Spiel noch zu prüfen (siehe unten).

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

Wird beim ersten Start geschrieben (eine ältere Datei wird als `.bak` behalten). Jeder Befehl ist eine Konsolenzeile
wie in Squad Link: `{id}` = Schiff bzw. Crewmitglied, `{target}` = Ziel, `{ship}` = Zielschiff, `{value}` = Distanz
in Metern bzw. Direktive (0 Jump at shields down, 1 Jump at hull breach, 2 No retreat), `{step}` = Distanz als Stufe
von Fleet Commander (0 = 150 m bis 10 = 2500 m). Mehrere Zeilen mit ` | `, Alternativen mit ` || `,
`{quest:EditorID}` und `{global:EditorID}` werden aufgelöst.

Fleet Commander (aus seinen Skripten in `fleet commander - main.ba2`):

| Befehl | Zeile | Was Fleet Commander dabei tut |
|---|---|---|
| `attack` | `{id}.cf "SpaceshipReference.SetAlert" 1 \| {id}.cf "SpaceshipReference.StartCombat" {target} 1 \| {target}.cf "SpaceshipReference.StartCombat" {id} 1` | Angriffsbefehl; das Ziel nimmt danach das Begleitschiff als bevorzugtes Ziel; nimmt das Begleitschiff ihn nicht an, sendet Fleet Link die Zeile alle 3 s erneut (höchstens 10-mal), bis das Spiel das Ziel als sein Kampfziel nennt |
| `provoke` | `fl:alarm {target}` | vor dem Angriff auf ein neutrales Schiff, einmal je Befehl: Angriffsalarm wie bei einem eigenen Angriff (Kopfgeld, Fraktion wird feindlich); Passagiere an Bord des eigenen Schiffs verlassen vorher die Verbrechensfraktion des Ziels (leer = aus) |
| `calm` | leer | kein Befehl mehr auf dem Ziel, es ist aber noch da |
| `distance` | `fl:setav {id} FC_AVIF_FollowDistance {step}` | Sein Folge-Paket liest den Wert des Schiffs als Stufe (150 bis 2500 m) |
| `directive` | `fl:global FC_GLOB_FleeCombat {value} \| cqf {form:FC_QUST_Manager} "FC_Script_FleetManager.ApplyFleeCombat"` | Gilt für die ganze Flotte |
| `jump` | `cqf … "FC_Script_FleetManager.OnActorValueLessThan" {id} Health` | Sein Rückzug: GRV-Sprung aus dem Kampf, Hülle und Schild werden aufgefüllt; das Schiff kommt beim nächsten Sprung mit |
| `assign` | `cqf … "FC_Script_FleetManager.AssignCrewToShip" {id} {ship}` | |
| `unassign` | `cqf … "FC_Script_FleetManager.DismissCrewFromShip" {id} {ship} 1` | Fleet Commander bringt die Person zurück (aufs Heimatschiff oder an ihren Stammplatz, je nach seiner Einstellung); Fleet Link listet sie weiter als freie Crew |
| `pilot` | `cqf … "FC_Script_FleetManager.AssignPilot" {id} {ship}` | |
| `fire` | `cqf … "FC_Script_FleetManager.FireCrewMember" {id}` | |
| `fleet_add` | `cqf … "FC_Script_FleetManager.AddShipToActiveFleet" {id}` | Nimmt die bisherige Crew vom Schiff; höchstens so viele Schiffe, wie der Rang in Raumschiffkommando erlaubt |
| `fleet_remove` | `cqf … "FC_Script_FleetManager.RemoveShipFromActiveFleet" {id}` | Zieht die ganze Crew des Schiffs ab |
| `summon` | `fl:arrive {id} \| {id}.cf "ObjectReference.Disable" 0 \| {id}.cf "ObjectReference.MoveNear" {target} 2 1 2 \| {id}.cf "SpaceshipReference.EnableWithGravJump" \| cqf … RefreshShipFollowerAI {id} \| cqf … MoveAllCrewToShip {id} \| cqf … ApplyFleeCombat` | Holt ein einzelnes Begleitschiff per GRV-Sprung zu dir (wie Fleet Commanders MoveFleet, nur für dieses Schiff; erst ausgeblendet, damit auch ein am Boden hinzugefügtes Schiff springt); Fleet Link ruft es, wenn ein Begleitschiff einen Piloten bekommt und nicht in der Nähe ist. `fl:arrive` protokolliert den Zustand des Schiffs vor und nach dem Sprung und blendet es ein, falls es nach 2,5 s noch ausgeblendet ist. Kommt das Schiff nach etwa 12 s nicht, nimmt Fleet Link es einmal aus der Flotte (Fleet Commander lagert es ein) und nach 6 s wieder hinein; dann ruft es das Schiff erneut |
| `summon_all` | `cqf … "FC_Script_FleetManager.MoveFleet" 1` | Ersatz, falls das einzelne Schiff nach 5 s nicht da ist: versetzt alle Begleitschiffe |
| `settle` | `cqf … "FC_Script_FleetManager.MoveAllCrewToShip" {id} \| cqf … "RefreshShipFollowerAI" {id}` | 1,5 s nach der Ankunft eines geholten Schiffs: Crew und Pilot an Bord, Antrieb und KI ein |

Stammcrew: Verlässt ein Schiff über das Handy die Flotte, merkt sich Fleet Link pro Charakter Pilot und Crew. Kommt es
über das Handy zurück, setzt Fleet Link sie nach 2,5 Sekunden wieder ein (wer inzwischen auf einem anderen Schiff,
fort oder gefeuert ist, bleibt, wo er ist; das Handy sagt, wer fehlt). Welche Schiffe in der aktiven Flotte sind,
verrät Fleet Commander nicht: Fleet Link zählt ein Schiff dazu, wenn es mit dir fliegt oder über das Handy
hinzugefügt wurde.

Die App liest außerdem die Distanz jedes Schiffs (`FC_AVIF_FollowDistance`) und die Direktive (`FC_GLOB_FleeCombat`)
aus dem Spiel, sodass Änderungen am Terminal von Fleet Commander auch im Handy stehen.

`[status]`: `shield_av` (Schildwert eines Schiffs) und `stations` (Wörter in Stationsnamen).

## Was das Plugin im Spiel liest (erster Stand, im Spiel zu prüfen)

- Kontakte: alle Referenzen in der Zelle deines Schiffs, gefunden über die Formular-Tabelle des Spiels (die eigene
  Liste der Zelle passt nicht zu dieser Spielversion). Neue Objekte erscheinen nach spätestens etwa zwei Sekunden.
- Feindlich: wer dein Schiff oder ein Begleitschiff angreift (Ziel aus der KI des Schiffs).
- Flotte: Schiffe mit angeheuerter Crew als Pilot, das Heimatschiff und Schiffe mit deiner Crew in der Crewliste.
- Crew: Mitglieder der CurrentCrewFaction, Fähigkeiten aus ihren Perks mit Rang.

Alles steht in `Documents\My Games\Starfield\SFSE\Logs\StarPhoneFleetLink.log`.

## Bauen

GitHub Actions (`.github/workflows/build.yml`) baut mit xmake und MSVC auf Windows, führt `FleetTest` aus und lädt
die Testbilder hoch. Lokal: `xmake build StarPhoneFleetLink`, Tests mit `xmake build FleetTest` und
`xmake run FleetTest <Ordner> [Schriftdatei]`.

Der Kern in `src/core` kommt ohne Spiel- und Windows-Header aus; `src/plugin.cpp` verbindet ihn mit Handy und Spiel.
