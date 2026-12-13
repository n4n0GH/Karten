// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QColor>
#include <QFont>
#include <QPointer>
#include <QQuickPaintedItem>

#include <memory>

class KWindowShadow;
namespace KDecoration3
{
class Decoration;
class DecorationSettings;
}

/// The window decoration as Karten draws it itself, when the map is to reach
/// up into the title bar: the buttons of the decoration the user has chosen
/// in Plasma's settings, and what the rest of the title bar needs to look
/// like it. Only the main window has it; QML draws the rest (TitleBar.qml).
///
/// The decoration's own plugin is loaded into Karten and given a stand-in
/// for the window, through KDecoration's private bridge API, which KWin's
/// settings page uses for its previews too. Of what the plugin would draw,
/// only the buttons are painted, so that the map shows through the rest. So
/// the plugin decides how the buttons look and where they go, and they hover
/// and animate as on every other window.
///
/// Without a plugin (in a Flatpak, which cannot load the desktop's, or when
/// built without KDecoration) `themed` is false, and the QML side draws
/// buttons of its own, in the order chosen in Plasma's settings.
///
/// The item also gives the frameless window a shadow: the decoration's, or
/// a plain one.
class WindowDecoration : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    /// Whether the decoration's plugin draws the buttons.
    Q_PROPERTY(bool themed READ isThemed NOTIFY decorationChanged)
    /// How high the decoration's title bar is.
    Q_PROPERTY(qreal titleBarHeight READ titleBarHeight NOTIFY geometryChanged)
    /// Where the decoration leaves room for the title, between its buttons.
    /// Empty when not themed.
    Q_PROPERTY(QRectF titleArea READ titleArea NOTIFY geometryChanged)
    /// The title bar's colours in the colour scheme, for the window being active or not.
    Q_PROPERTY(QColor backgroundColor READ backgroundColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor textColor READ textColor NOTIFY colorsChanged)
    /// The font of window titles.
    Q_PROPERTY(QFont font READ font NOTIFY fontChanged)
    /// The buttons on either side, as Button values, for drawing them without a plugin.
    Q_PROPERTY(QList<int> leftButtons READ leftButtons NOTIFY buttonsChanged)
    Q_PROPERTY(QList<int> rightButtons READ rightButtons NOTIFY buttonsChanged)
    /// What a double click on the title bar does, as chosen in Plasma's settings.
    Q_PROPERTY(TitleBarAction doubleClickAction READ doubleClickAction NOTIFY buttonsChanged)
    /// Whether a double click on the menu button closes the window.
    Q_PROPERTY(bool closeOnDoubleClickOnMenu READ closeOnDoubleClickOnMenu NOTIFY buttonsChanged)

public:
    /// The buttons Karten's window can offer. Those for things that a
    /// Wayland client cannot ask for (keep above, all desktops, shading)
    /// are left out.
    enum Button {
        MenuButton,
        MinimizeButton,
        MaximizeButton,
        CloseButton,
        Spacer,
    };
    Q_ENUM(Button)

    enum TitleBarAction {
        NoAction,
        Maximize,
        Minimize,
        Close,
    };
    Q_ENUM(TitleBarAction)

    explicit WindowDecoration(QQuickItem *parent = nullptr);
    ~WindowDecoration() override;

    bool isThemed() const;
    qreal titleBarHeight() const;
    QRectF titleArea() const;
    QColor backgroundColor() const;
    QColor textColor() const;
    QFont font() const;
    QList<int> leftButtons() const;
    QList<int> rightButtons() const;
    TitleBarAction doubleClickAction() const;
    bool closeOnDoubleClickOnMenu() const;

    void paint(QPainter *painter) override;

    /// The colours of the colour scheme's title bars ("WM" group).
    struct Colors {
        QColor activeBackground, activeForeground, activeBlend, activeFrame;
        QColor inactiveBackground, inactiveForeground, inactiveBlend, inactiveFrame;
    };
    const Colors &colors() const;

    /// What kwinrc says about the decoration.
    struct Config {
        QString library;
        QString theme;
        QString buttonsLeft;
        QString buttonsRight;
        bool closeOnDoubleClickOnMenu = false;
        TitleBarAction doubleClickAction = Maximize;
    };
    const Config &config() const;

    /// The window's size without the decoration's borders, as the plugin sees it.
    QSizeF clientSize() const;

Q_SIGNALS:
    void decorationChanged();
    void geometryChanged();
    void colorsChanged();
    void fontChanged();
    void buttonsChanged();
    /// The menu button was pressed: show the window menu below this rectangle.
    void windowMenuRequested(const QRectF &rect);
    /// The decoration's tooltip for the button under the pointer.
    void toolTipRequested(const QString &text);
    void toolTipHidden();

protected:
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void hoverEnterEvent(QHoverEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseUngrabEvent() override;

private Q_SLOTS:
    /// KWin's settings were changed: another decoration, other buttons.
    void reloadConfig();

private:
    void readConfig();
    void readColors();
    void loadDecoration();
    void unloadDecoration();
    void connectWindow(QQuickWindow *window);
    void windowStateChanged();
    void updateShadow();
    bool buttonAt(const QPointF &position) const;
    void forwardHover(QEvent::Type type, const QPointF &position);
    void forwardMouse(QMouseEvent *event);

    Config m_config;
    Colors m_colors;
    bool m_maximized = false;
    QPointF m_lastHover;
    QPointer<QQuickWindow> m_window;
    std::unique_ptr<KWindowShadow> m_shadow;

    // Only filled when built with KDecoration.
    struct Plugin;
    friend struct Plugin;
    std::unique_ptr<Plugin> m_plugin;
};
