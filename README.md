# RetroIDE-C

Eigenstaendige C-Version der RetroIDE fuer Windows im Stil von **Borland C++ 2.0**
(Turbo Vision). Die Oberflaeche verwendet PDCurses (`WinGUI` mit UTF-8-Rahmen,
Mausbedienung, roten Menue-Hotkeys, gruenen Auswahlbalken und Dialogschatten).

> Erstellt mit Unterstützung der KI **Antigravity** (Google DeepMind).

## Download

Fertige Windows-x64-Version (`RetroIDE-C.exe` + `libpdcurses.dll`):  
[Releases (v1.0.0)](https://github.com/markusstrausz/RetroIDE-C/releases/tag/v1.0.0)

## Screenshots

### Arduino-Sketch & Direkt-Build (`avr-gcc` ohne Arduino CLI)
![Arduino-Sketch mit Borland-C++-2.0-Farbschema und erfolgreichem Build](screenshots/editor-build.png)

### Menueleiste & C-Syntax-Highlighting
![Geoeffnetes Dropdown-Menue mit roten Hotkeys und gruenem Auswahlbalken](screenshots/menu-dropdown.png)

### Klassischer Turbo-Vision-Dialog
![About-Dialog mit weissem Doppelrahmen, schwarzem Schatten und gruenem OK-Button](screenshots/about-dialog.png)

## Voraussetzungen

- Windows Terminal oder ein anderes interaktives Windows-Terminal
- CMake und Ninja
- MinGW-w64 GCC und PDCurses aus MSYS2 UCRT64
- Fuer AVR/Arduino ohne Arduino IDE: `avr-gcc`, `avr-g++`, `avr-gcc-ar`,
  `avr-objcopy`, `avr-size` und `avrdude` (im `PATH`, `Arduino15` oder `.platformio`),
  plus AVR-Core fuer `.ino`-Sketches oder `avr:bare:*`-Ziele fuer reines C/C++
- Optional: `arduino-cli` im `PATH` (umschaltbar unter Arduino -> Compiler-Modus wechseln)
- Fuer C/C++-Builds: `gcc`/`g++` oder `clang`/`clang++` (im `PATH` oder z. B.
  `C:\msys64\ucrt64\bin`); fuer Formatierung `clang-format`

## Einrichten und Bauen

Installiere MSYS2 sowie CMake. Installiere dann im MSYS2-Terminal die
UCRT64-Pakete:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pdcurses
```

In VS Code waehle den CMake-Konfigurations-Preset **MSYS2 UCRT64** und starte
**CMake: Build**. Der Preset geht von der standardmaessigen MSYS2-Installation
unter `C:\msys64` aus; bei abweichendem Installationspfad passe `CMAKE_C_COMPILER`,
`CMAKE_MAKE_PROGRAM` und `PDCURSES_ROOT` in `CMakePresets.json` an.

Die ausfuehrbare Datei liegt unter `build\RetroIDE-C.exe`; die PDCurses-DLL wird
beim Build daneben kopiert. Starte die IDE in Windows Terminal mit
`.\build\RetroIDE-C.exe`. Das Programm benoetigt keine Python-Installation und
verwendet die Arduino CLI aus dem `PATH`.

## Bedienung

| Taste | Funktion |
| --- | --- |
| F1 | Hilfe |
| F2 / F3 / F8 | Speichern / Oeffnen / Speichern unter |
| F4 | Board und Port eingeben |
| F5 / F6 | Kompilieren / kompilieren und hochladen |
| F7 | Zwischen Editor und Ausgabe wechseln |
| F9 / Ctrl+W | Neuer / aktiven Reiter schliessen |
| F10 / Ctrl+Q | Beenden |
| F11 / F12 | Naechster Reiter / geteilte Ansicht |
| Ctrl+F / Ctrl+R / Ctrl+G | Suchen / Ersetzen / Gehe zu Zeile |
| Ctrl+Z / Ctrl+Y | Rueckgaengig / Wiederholen |
| Ctrl+Space, dann Ctrl+C/X | Markieren und Auswahl kopieren/ausschneiden |
| Alt+M / Alt+P / Alt+E / Alt+C / Alt+F | Menue / Projektbaum / Build-Meldungen / Ergaenzen / Format |
| Ctrl+L / Ctrl+G | Gehe zu Zeile |
| Esc, dann M | Menue (falls Alt-Tasten vom Terminal abgefangen werden) |
| Tab in geteilter Ansicht | Aktives Editorfenster wechseln |

RetroIDE-C orientiert sich in Optik und Bedienung an der Python-Version
`RetroIDE`: klassisches Borland-Blau/Cyan-Farbschema mit Fensterschatten,
Dropdown-Menueleiste, anklickbaren Reitern, Projektbaum (`Alt+P`),
Fensterschaltflaechen (`[_]`, `[o]`, `[X]`), Trenner-Ziehen per Maus,
Syntaxfarben fuer C/C++/Arduino, Suchen/Ersetzen, Diagnose-Spruengen,
Undo-Verlauf, Wortvervollstaendigung, `clang-format`, direktem Compiler-Aufruf
(`avr-gcc`/`avrdude`, `gcc`/`clang` ohne Arduino CLI) sowie optional Arduino CLI.
Standard- und Bibliotheksbeispiele koennen als Kopie geoeffnet werden.
Board und serieller Port lassen sich ueber `F4` auswaehlen. Serieller Monitor
und Plotter stehen im Menue unter `Arduino` zur Verfuegung.

Die C-Variante ist ein eigenes Projekt und wird unabhaengig von
`RetroIDE.exe` gebaut. Sie hat keine Python-Abhaengigkeiten und unterstuetzt
Mausbedienung (Klick, Hover, Scrollrad, Fensterschaltflaechen `[■]` und `1=[↑]`,
Trenner-Ziehen), `Alt`-Menue-Hotkeys (`Alt+D`, `Alt+B`, `Alt+A`, `Alt+N`, `Alt+M`)
sowie Standard- und Bibliotheksbeispiele. Die Textverarbeitung ist bytebasiert;
UTF-8-Dateien bleiben beim Lesen und Schreiben erhalten. Ohne Markierung
arbeiten die Zwischenablagebefehle zeilenweise.
