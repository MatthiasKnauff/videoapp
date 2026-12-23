# Video-App – Klick-Schnitt für 360°- und flache Videos

Version 1.0 · Windows 64 Bit · C++ / Qt 6 / FFmpeg 8.1 · ein Ordner, keine Installation

## Starten

ZIP entpacken, `Video-App.exe` starten. Alle benötigten Bibliotheken (Qt, FFmpeg, dovi_tool) liegen im Ordner.

Windows Smart App Control kann unsignierte Programme blockieren. Dann hilft nur: Smart App Control
in den Windows-Sicherheitseinstellungen ausschalten (ein Ausnahme-Eintrag je Programm ist dort nicht möglich).

## Was die App kann

- **Dateien**: Insta360 (.insv, z. B. X4), DJI 360° (.osv, z. B. Avata 360), flache Videos (.mp4/.mov, auch iPhone).
  Dateien links hineinziehen oder „Videos importieren …“. Beim Import entsteht eine kleine Vorschau-Datei.
- **Klick-Schnitt**: Datei wählen, in die Zeitleiste klicken – ein Clip mit der oben eingestellten Länge
  (2 s / 3 s / 5 s oder frei) entsteht um die Klickstelle. Clipgrenzen lassen sich an den Griffen ziehen,
  überlappende Clips derselben Datei werden zusammengeführt. Taste **C** setzt einen Clip am Abspielkopf.
- **Blick**: Ziehen im Bild = Blickrichtung, Mausrad = Sichtfeld (30°–360°). Blickarten wie in den Handy-Apps:
  Automatisch (nach Sichtfeld), Linear, Dewarp/UltraWide, MegaView, Fischauge, Kleiner Planet/Kristallkugel, Rundumbild.
  Keyframes für die Blickführung innerhalb eines Clips (weich/linear/halten), Bewegungsvorlagen (Kleiner Planet → Normal,
  Orbit 360°, Himmel → Vorne, Zoom, Selfie, Vorne, Hyperlapse) und **Motivverfolgung**: „Motiv verfolgen“ drücken, ins Bild
  klicken – der Blick folgt dem Motiv durch den ganzen Clip.
- **Stitching** direkt aus den Herstellerkalibrierungen (Insta360-Offsets, DJI-Dewarp), mit
  Zwei-Band-Überblendung, Belichtungsangleich an der Naht, Nahtverlauf gegen Parallaxe und
  Parallaxe-Ausgleich; Selfie-Stick wird ausgeblendet.
- **Stabilisierung** aus den Lagedaten der Kamera (DJI-Quaternionen, Insta360-Gyro/Beschleunigung):
  Horizont gerade und Richtung folgt (Standard), Richtung fest, nur Horizont, aus.
- **Film-Ansicht**: alle Clips nacheinander mit Übergängen (Überblenden, Schwarz, Weiß, Wischen, Zoom, Kreis,
  Schwenk); Übergang je Clip wählbar. **Clip-Ansicht**: eine Datei mit ihren Clips.
- **Tempo** je Clip (0,25× … 8×, rückwärts) oder als **Tempo-Rampe** (Stützstellen, dazwischen gleitend – Bild und Ton
  folgen), Speed-Ramp-Vorlagen (schnell hin, auf den Beat abbremsen), Spiegeln, Farbe (Belichtung, Helligkeit,
  Kontrast, Sättigung, Schärfe), **Entrauschen** für Nachtaufnahmen (räumlich und über Nachbarbilder).
- **Musik**: freie Musik in Openverse und Jamendo suchen (Vorhören, Lizenz wird gespeichert) oder eigene Datei;
  Beat-Erkennung – mit „auf Beat schneiden“ rasten die Clipgrenzen auf die Beats. Ton in der Vorschau.
- **Export**: Hochformat 9:16 (Standard), 4:5, 1:1, 16:9, 2,35:1 · 4K/2,7K/Full HD/HD ·
  HDR HLG oder PQ (HEVC 10 Bit), Dolby Vision 8.1 (über dovi_tool), SDR HEVC oder H.264.
  Mit Nvidia-Karte wird NVENC genutzt, sonst x265/x264.
- **Projekt** speichern/öffnen (.vaprojekt), Rückgängig/Wiederholen (Menü „Projekt“ oben links).

## Tasten

Leertaste Abspielen/Pause · ←/→ ein Bild (mit Umschalt: 1 s) · Pos1/Ende · C Clip setzen ·
Entf Clip löschen · Tab Clip-/Film-Ansicht · Strg+Z/Y · Strg+S/O/N · Strg+E Export · Strg+Mausrad Zoom Zeitleiste

## Kommandozeile

`videoapp-cli.exe info <datei>` · `still <datei> --zeit 3 --aus bild.png [--rundum] [--stab horizont-folgt]` ·
`schnell <datei> --klicks 5,12,20 --laenge 3 --aus film.mp4 --format hlg --seite 9:16`

## Zwischendateien

Vorschau-Dateien liegen unter `%LOCALAPPDATA%\Knauff\VideoApp\vorschau` und können jederzeit gelöscht werden.
