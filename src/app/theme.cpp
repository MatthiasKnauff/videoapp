#include "theme.h"
#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStyleFactory>
#include <QStyleHints>

namespace va::app::theme {

static QPixmap draw(Glyph g, const QColor& c)
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(c, 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (g == Glyph::Redo) { // Spiegelbild von Rückgängig
        p.translate(64, 0);
        p.scale(-1, 1);
    }
    switch (g) {
    case Glyph::Play:
        p.setBrush(c);
        p.drawPolygon(QPolygonF { { 21, 14 }, { 21, 50 }, { 50, 32 } });
        break;
    case Glyph::Pause:
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(16, 12, 11, 40), 3, 3);
        p.drawRoundedRect(QRectF(37, 12, 11, 40), 3, 3);
        break;
    default: {
        QPainterPath path(QPointF(12, 24));
        path.lineTo(38, 24);
        path.arcTo(QRectF(26, 24, 26, 26), 90, -180);
        path.lineTo(24, 50);
        p.drawPath(path);
        p.drawPolyline(QPolygonF { { 24, 12 }, { 12, 24 }, { 24, 36 } });
    }
    }
    return pm;
}

QIcon icon(Glyph g, const QColor& color)
{
    QIcon ic(draw(g, color));
    QColor off = kMuted;
    off.setAlpha(90);
    ic.addPixmap(draw(g, off), QIcon::Disabled);
    return ic;
}

static const char* kSheet = R"(
QWidget { color: #e6e9ec; }
QMainWindow, QDialog, QStatusBar, QToolBar { background: #16191d; }
QMainWindow::separator { background: #2c3239; width: 1px; height: 1px; }
QSplitter::handle { background: #16191d; height: 6px; }
QSplitter::handle:hover { background: #2c3239; }
QStatusBar { border-top: 1px solid #2c3239; }
QStatusBar { padding: 0 10px; }
QStatusBar::item { border: none; }
QStatusBar QLabel, QLabel[muted="true"] { color: #959ea8; }
QLabel[heading="true"] { font-weight: 600; font-size: 11pt; }
QLabel:disabled, QCheckBox:disabled, QGroupBox:disabled { color: #59616a; }
QToolTip { background: #2b3138; color: #e6e9ec; border: 1px solid #434b54; padding: 5px; }

QToolBar { border: none; border-bottom: 1px solid #2c3239; padding: 7px 10px; spacing: 4px; }
QToolBar::separator { background: #2c3239; width: 1px; margin: 5px 8px; }

QToolButton { background: transparent; border: none; border-radius: 6px; padding: 6px 10px; }
QToolButton:hover { background: #23282e; }
QToolButton:pressed { background: #2f363d; }
QToolButton:checked { background: #39414a; color: #ffffff; }
QToolButton:disabled { color: #59616a; }
QToolButton[popupMode="2"] { padding-right: 22px; }
QToolButton::menu-indicator { image: url(:/icons/down.png); width: 12px; height: 12px;
  subcontrol-origin: padding; subcontrol-position: center right; right: 6px; }
QFrame#segment { background: #0e1013; border-radius: 8px; }
QFrame#segment QToolButton { padding: 5px 12px; }
QToolButton#play { background: #e6e9ec; border-radius: 19px; padding: 0; }
QToolButton#play:hover { background: #ffffff; }

QPushButton { background: #23282e; border: 1px solid #343b43; border-radius: 6px; padding: 6px 12px; }
QPushButton:hover { background: #2d333a; border-color: #434b54; }
QPushButton:pressed { background: #1c2025; }
QPushButton:disabled { color: #59616a; background: #1b1f23; border-color: #262b31; }
QPushButton:default, QPushButton[primary="true"] { background: #f5b83d; border-color: #f5b83d; color: #1a1407; font-weight: 600; }
QPushButton:default:hover, QPushButton[primary="true"]:hover { background: #ffc857; border-color: #ffc857; }
QPushButton:default:disabled { background: #3a3222; border-color: #3a3222; color: #8a7a55; }

QComboBox, QAbstractSpinBox, QLineEdit { background: #23282e; border: 1px solid #343b43; border-radius: 6px;
  padding: 4px 8px; min-height: 20px; selection-background-color: #f5b83d; selection-color: #1a1407; }
QComboBox:hover, QAbstractSpinBox:hover, QLineEdit:hover { border-color: #4a535d; }
QComboBox:focus, QAbstractSpinBox:focus, QLineEdit:focus, QPushButton:focus { border-color: #f5b83d; }
QComboBox:disabled, QAbstractSpinBox:disabled, QLineEdit:disabled { color: #59616a; background: #1b1f23; border-color: #262b31; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox::down-arrow { image: url(:/icons/down.png); width: 12px; height: 12px; }
QAbstractSpinBox { padding-right: 20px; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { border: none; background: transparent; width: 18px; }
QAbstractSpinBox::up-arrow { image: url(:/icons/up.png); width: 10px; height: 10px; }
QAbstractSpinBox::down-arrow { image: url(:/icons/down.png); width: 10px; height: 10px; }
QComboBox QAbstractItemView, QMenu { background: #1f2329; border: 1px solid #3a424b; padding: 4px; outline: none;
  selection-background-color: #39414a; selection-color: #ffffff; }
QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }
QMenu::item:selected { background: #39414a; }
QMenu::item:disabled { color: #59616a; }
QMenu::separator { height: 1px; background: #343b43; margin: 4px 8px; }

QCheckBox { spacing: 7px; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid #4a535d; border-radius: 4px; background: #23282e; }
QCheckBox::indicator:hover { border-color: #959ea8; }
QCheckBox::indicator:checked { background: #f5b83d; border-color: #f5b83d; image: url(:/icons/check.png); }

QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: #343b43; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: #cdd3d9; }
QSlider::handle:horizontal:hover, QSlider::handle:horizontal:focus { background: #f5b83d; }
QSlider::handle:horizontal:disabled { background: #434b54; }

QGroupBox { border: none; margin-top: 12px; padding: 24px 0 4px 0; font-weight: 600; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 0; padding: 10px 0 0 0; }

QListWidget, QTableWidget { background: #0e1013; border: 1px solid #2c3239; border-radius: 6px; outline: none;
  gridline-color: #2c3239; selection-background-color: #39414a; selection-color: #ffffff; }
QListWidget#media { background: transparent; border: none; }
QHeaderView::section { background: #1f2329; color: #959ea8; border: none; border-bottom: 1px solid #2c3239; padding: 6px; }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { width: 10px; background: transparent; }
QScrollBar:horizontal { height: 10px; background: transparent; }
QScrollBar::handle { background: #3a424b; border-radius: 3px; margin: 2px; }
QScrollBar::handle:vertical { min-height: 28px; }
QScrollBar::handle:horizontal { min-width: 28px; }
QScrollBar::handle:hover { background: #59616a; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QTabWidget::pane { border: none; border-top: 1px solid #2c3239; }
QTabBar::tab { background: transparent; color: #959ea8; padding: 8px 14px; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #e6e9ec; border-bottom-color: #f5b83d; }
QProgressBar { background: #23282e; border: none; border-radius: 4px; text-align: center; min-height: 18px; }
QProgressBar::chunk { background: #8a6a28; border-radius: 4px; }
)";

void apply(QApplication& app)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark); // dunkle Titelleiste und Systemdialoge
#endif
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, kWindow);
    p.setColor(QPalette::WindowText, kText);
    p.setColor(QPalette::Base, kBack);
    p.setColor(QPalette::AlternateBase, kWindow);
    p.setColor(QPalette::Text, kText);
    p.setColor(QPalette::PlaceholderText, kMuted);
    p.setColor(QPalette::Button, kField);
    p.setColor(QPalette::ButtonText, kText);
    p.setColor(QPalette::ToolTipBase, kField);
    p.setColor(QPalette::ToolTipText, kText);
    p.setColor(QPalette::Highlight, kAccent);
    p.setColor(QPalette::HighlightedText, QColor(0x1a, 0x14, 0x07));
    p.setColor(QPalette::Link, kAccent);
    for (auto r : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText }) p.setColor(QPalette::Disabled, r, QColor(0x59, 0x61, 0x6a));
    app.setPalette(p);
    app.setStyleSheet(kSheet);
}

} // namespace va::app::theme
