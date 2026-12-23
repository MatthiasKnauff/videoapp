// Erscheinungsbild der App: dunkles Farbschema, Stylesheet und gezeichnete Symbole an einer Stelle.
#pragma once
#include <QColor>
#include <QIcon>

class QApplication;

namespace va::app::theme {

inline const QColor kBack { 0x0e, 0x10, 0x13 };     // Vorschau, Hintergrund der Zeitleiste
inline const QColor kWindow { 0x16, 0x19, 0x1d };   // Fenster und Seitenleisten
inline const QColor kField { 0x23, 0x28, 0x2e };    // Eingabefelder, Knöpfe
inline const QColor kLine { 0x2c, 0x32, 0x39 };     // Trennlinien
inline const QColor kText { 0xe6, 0xe9, 0xec };
inline const QColor kMuted { 0x95, 0x9e, 0xa8 };
inline const QColor kAccent { 0xf5, 0xb8, 0x3d };   // Auswahl und Hauptaktion
inline const QColor kClip { 0x6f, 0xa8, 0xdc };     // nicht gewählte Clips
inline const QColor kMusic { 0x5f, 0xc0, 0xa4 };

enum class Glyph { Play, Pause, Undo, Redo };
QIcon icon(Glyph g, const QColor& color = kText);
void apply(QApplication& app);

} // namespace va::app::theme
