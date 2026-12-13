// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "windowdecoration.h"

#include <KConfigGroup>
#include <KSharedConfig>
#include <KWindowShadow>

#include <QDBusConnection>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QPainter>
#include <QPalette>
#include <QQuickWindow>

#ifdef KARTEN_HAVE_KDECORATION
#include <KDecoration3/DecoratedWindow>
#include <KDecoration3/Decoration>
#include <KDecoration3/DecorationButton>
#include <KDecoration3/DecorationSettings>
#include <KDecoration3/DecorationShadow>
#include <KDecoration3/Private/DecoratedWindowPrivate>
#include <KDecoration3/Private/DecorationBridge>
#include <KDecoration3/Private/DecorationSettingsPrivate>
#include <KPluginFactory>
#include <KPluginMetaData>
#endif

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(lcDecoration, "karten.decoration", QtWarningMsg)

namespace
{
/// The letters by which kwinrc names the buttons, as far as Karten offers them.
std::optional<WindowDecoration::Button> buttonOf(QChar letter)
{
    switch (letter.unicode()) {
    case 'M':
        return WindowDecoration::MenuButton;
    case 'I':
        return WindowDecoration::MinimizeButton;
    case 'A':
        return WindowDecoration::MaximizeButton;
    case 'X':
        return WindowDecoration::CloseButton;
    case '_':
        return WindowDecoration::Spacer;
    default:
        // On all desktops, keep above or below, shade, context help,
        // application menu, exclude from capture: nothing a Wayland client
        // can do for itself.
        return std::nullopt;
    }
}

QList<int> buttonsOf(const QString &letters)
{
    QList<int> buttons;
    for (const QChar letter : letters) {
        if (const auto button = buttonOf(letter)) {
            buttons.append(*button);
        }
    }
    return buttons;
}

/// KWin's settings. In a Flatpak the configuration folder is the sandbox's
/// own; the host's file is read where Flatpak says it is (the manifest lets
/// it be read).
QString kwinrcPath()
{
    if (!QFile::exists(u"/.flatpak-info"_s)) {
        return u"kwinrc"_s;
    }
    QString config = qEnvironmentVariable("HOST_XDG_CONFIG_HOME");
    if (config.isEmpty()) {
        config = QDir::homePath() + u"/.config"_s;
    }
    return config + u"/kwinrc"_s;
}

/// A plain shadow for when no decoration provides one: the image is cut
/// into tiles around its middle pixel.
QImage plainShadow(int radius)
{
    const int size = radius * 2 + 1;
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const qreal distance = std::hypot(x - radius, y - radius) / radius;
            const qreal fade = std::max(0.0, 1.0 - distance);
            image.setPixelColor(x, y, QColor(0, 0, 0, qRound(64 * fade * fade)));
        }
    }
    return image;
}
}

#ifdef KARTEN_HAVE_KDECORATION
namespace
{
using KDecoration3::DecorationButtonType;

QList<DecorationButtonType> decorationButtonsOf(const QString &letters)
{
    QList<DecorationButtonType> buttons;
    for (const QChar letter : letters) {
        switch (buttonOf(letter).value_or(WindowDecoration::Spacer)) {
        case WindowDecoration::MenuButton:
            buttons.append(DecorationButtonType::Menu);
            break;
        case WindowDecoration::MinimizeButton:
            buttons.append(DecorationButtonType::Minimize);
            break;
        case WindowDecoration::MaximizeButton:
            buttons.append(DecorationButtonType::Maximize);
            break;
        case WindowDecoration::CloseButton:
            buttons.append(DecorationButtonType::Close);
            break;
        case WindowDecoration::Spacer:
            if (letter == u'_') {
                buttons.append(DecorationButtonType::Spacer);
            }
            break;
        }
    }
    return buttons;
}

/// The window as the decoration sees it.
class Window : public KDecoration3::DecoratedWindowPrivate
{
public:
    Window(KDecoration3::DecoratedWindow *window, KDecoration3::Decoration *decoration, WindowDecoration *item)
        : DecoratedWindowPrivate(window, decoration)
        , m_item(item)
    {
    }

    /// Where the decoration listens for changes.
    KDecoration3::DecoratedWindow *notifier()
    {
        return window();
    }

    bool isActive() const override
    {
        return qwindow() && qwindow()->isActive();
    }
    QString caption() const override
    {
        // As Qt names an untitled window to the window manager.
        const QString title = qwindow() ? qwindow()->title() : QString();
        return title.isEmpty() ? QGuiApplication::applicationDisplayName() : title;
    }
    bool isOnAllDesktops() const override
    {
        return false;
    }
    bool isShaded() const override
    {
        return false;
    }
    QIcon icon() const override
    {
        return QGuiApplication::windowIcon();
    }
    bool isMaximized() const override
    {
        return qwindow() && (qwindow()->windowStates() & Qt::WindowMaximized);
    }
    bool isMaximizedHorizontally() const override
    {
        return isMaximized();
    }
    bool isMaximizedVertically() const override
    {
        return isMaximized();
    }
    bool isKeepAbove() const override
    {
        return false;
    }
    bool isKeepBelow() const override
    {
        return false;
    }
    bool isCloseable() const override
    {
        return true;
    }
    bool isMaximizeable() const override
    {
        return isResizeable();
    }
    bool isMinimizeable() const override
    {
        return true;
    }
    bool providesContextHelp() const override
    {
        return false;
    }
    bool isModal() const override
    {
        return false;
    }
    bool isShadeable() const override
    {
        return false;
    }
    bool isMoveable() const override
    {
        return true;
    }
    bool isResizeable() const override
    {
        return qwindow() && qwindow()->minimumSize() != qwindow()->maximumSize();
    }
    qreal width() const override
    {
        return m_item->clientSize().width();
    }
    qreal height() const override
    {
        return m_item->clientSize().height();
    }
    QSizeF size() const override
    {
        return m_item->clientSize();
    }
    QPalette palette() const override
    {
        return QGuiApplication::palette();
    }
    Qt::Edges adjacentScreenEdges() const override
    {
        return isMaximized() ? Qt::Edges(Qt::TopEdge | Qt::LeftEdge | Qt::RightEdge | Qt::BottomEdge) : Qt::Edges();
    }
    qreal scale() const override
    {
        return qwindow() ? qwindow()->devicePixelRatio() : 1.0;
    }
    qreal nextScale() const override
    {
        return scale();
    }

    void requestShowToolTip(const QString &text) override
    {
        Q_EMIT m_item->toolTipRequested(text);
    }
    void requestHideToolTip() override
    {
        Q_EMIT m_item->toolTipHidden();
    }
    // Queued: the decoration is still handling the click.
    void requestClose() override
    {
        if (QQuickWindow *w = qwindow()) {
            QMetaObject::invokeMethod(w, &QWindow::close, Qt::QueuedConnection);
        }
    }
    void requestToggleMaximization(Qt::MouseButtons) override
    {
        if (QQuickWindow *w = qwindow()) {
            QMetaObject::invokeMethod(w, isMaximized() ? &QWindow::showNormal : &QWindow::showMaximized, Qt::QueuedConnection);
        }
    }
    void requestMinimize() override
    {
        if (QQuickWindow *w = qwindow()) {
            QMetaObject::invokeMethod(w, &QWindow::showMinimized, Qt::QueuedConnection);
        }
    }
    void requestShowWindowMenu(const QRect &rect) override
    {
        Q_EMIT m_item->windowMenuRequested(rect);
    }
    // Buttons that are never offered.
    void requestContextHelp() override
    {
    }
    void requestToggleOnAllDesktops() override
    {
    }
    void requestToggleShade() override
    {
    }
    void requestToggleKeepAbove() override
    {
    }
    void requestToggleKeepBelow() override
    {
    }

    QColor color(KDecoration3::ColorGroup group, KDecoration3::ColorRole role) const override
    {
        const WindowDecoration::Colors &c = m_item->colors();
        const bool active = group != KDecoration3::ColorGroup::Inactive;
        switch (role) {
        case KDecoration3::ColorRole::Frame:
            return active ? c.activeFrame : c.inactiveFrame;
        case KDecoration3::ColorRole::TitleBar:
            return active ? c.activeBackground : c.inactiveBackground;
        case KDecoration3::ColorRole::Foreground:
            return active ? c.activeForeground : c.inactiveForeground;
        }
        return QColor();
    }
    // As KWin puts it together: resource name and class.
    QString windowClass() const override
    {
        return QCoreApplication::applicationName() + u' ' + QGuiApplication::desktopFileName();
    }

    bool hasApplicationMenu() const override
    {
        return false;
    }
    bool isApplicationMenuActive() const override
    {
        return false;
    }
    void showApplicationMenu(int) override
    {
    }
    void requestShowApplicationMenu(const QRect &, int) override
    {
    }

private:
    QQuickWindow *qwindow() const
    {
        return m_item->window();
    }

    WindowDecoration *m_item;
};

/// KWin's settings for decorations, as far as they make sense here.
class Settings : public KDecoration3::DecorationSettingsPrivate
{
public:
    Settings(KDecoration3::DecorationSettings *parent, WindowDecoration *item)
        : DecorationSettingsPrivate(parent)
        , m_item(item)
    {
    }

    bool isOnAllDesktopsAvailable() const override
    {
        return false;
    }
    bool isAlphaChannelSupported() const override
    {
        return true;
    }
    bool isCloseOnDoubleClickOnMenu() const override
    {
        return m_item->config().closeOnDoubleClickOnMenu;
    }
    QList<DecorationButtonType> decorationButtonsLeft() const override
    {
        return decorationButtonsOf(m_item->config().buttonsLeft);
    }
    QList<DecorationButtonType> decorationButtonsRight() const override
    {
        return decorationButtonsOf(m_item->config().buttonsRight);
    }
    // There are no borders to grab: the window is resized at its edges inside.
    KDecoration3::BorderSize borderSize() const override
    {
        return KDecoration3::BorderSize::None;
    }
    QFont font() const override
    {
        return m_item->font();
    }
    QFontMetricsF fontMetrics() const override
    {
        return QFontMetricsF(font());
    }

private:
    WindowDecoration *m_item;
};

class Bridge : public KDecoration3::DecorationBridge
{
public:
    Bridge(WindowDecoration *item)
        : DecorationBridge(item)
        , m_item(item)
    {
    }

    std::unique_ptr<KDecoration3::DecoratedWindowPrivate> createClient(KDecoration3::DecoratedWindow *client, KDecoration3::Decoration *decoration) override
    {
        auto window = std::make_unique<Window>(client, decoration, m_item);
        m_window = window.get();
        return window;
    }
    std::unique_ptr<KDecoration3::DecorationSettingsPrivate> settings(KDecoration3::DecorationSettings *parent) override
    {
        return std::make_unique<Settings>(parent, m_item);
    }

    /// The window of the decoration last made.
    Window *m_window = nullptr;

private:
    WindowDecoration *m_item;
};
}

struct WindowDecoration::Plugin {
    Bridge *bridge = nullptr;
    std::shared_ptr<KDecoration3::DecorationSettings> settings;
    QPointer<KDecoration3::Decoration> decoration;
    Window *window = nullptr;

    KDecoration3::DecoratedWindow *notifier() const
    {
        return window ? window->notifier() : nullptr;
    }
};
#else
struct WindowDecoration::Plugin { };
#endif

WindowDecoration::WindowDecoration(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setFillColor(Qt::transparent);
    setAcceptHoverEvents(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton | Qt::RightButton);

    readConfig();
    readColors();
    qApp->installEventFilter(this);
    // Sent by the settings pages of KWin and of decorations after a change.
    QDBusConnection::sessionBus().connect(QString(), u"/KWin"_s, u"org.kde.KWin"_s, u"reloadConfig"_s, this, SLOT(reloadConfig()));
    // The decoration is made once there is a window: what it can do decides
    // which buttons the decoration shows.
}

WindowDecoration::~WindowDecoration()
{
    unloadDecoration();
}

void WindowDecoration::readConfig()
{
    KSharedConfigPtr kwinrc = KSharedConfig::openConfig(kwinrcPath(), KConfig::NoGlobals);
    kwinrc->reparseConfiguration();
    // Still named so in Plasma 6.
    const KConfigGroup decoration(kwinrc, u"org.kde.kdecoration2"_s);
    m_config.library = decoration.readEntry("library", u"org.kde.breeze"_s);
    m_config.theme = decoration.readEntry("theme", QString());
    m_config.buttonsLeft = decoration.readEntry("ButtonsOnLeft", u"MS"_s);
    m_config.buttonsRight = decoration.readEntry("ButtonsOnRight", u"HIAX"_s);
    m_config.closeOnDoubleClickOnMenu = decoration.readEntry("CloseOnDoubleClickOnMenu", false);

    const QString doubleClick = KConfigGroup(kwinrc, u"Windows"_s).readEntry("TitlebarDoubleClickCommand", u"Maximize"_s);
    m_config.doubleClickAction = doubleClick.startsWith(u"Maximize"_s) ? Maximize
        : doubleClick == u"Minimize"_s                                 ? Minimize
        : doubleClick == u"Close"_s                                    ? Close
                                                                       : NoAction;
}

void WindowDecoration::readColors()
{
    // The colour scheme Karten uses, which may not be the desktop's.
    const QString path = qApp->property("KDE_COLOR_SCHEME_PATH").toString();
    KSharedConfigPtr scheme = path.isEmpty() ? KSharedConfig::openConfig(u"kdeglobals"_s) : KSharedConfig::openConfig(path, KConfig::SimpleConfig);
    scheme->reparseConfiguration();
    const KConfigGroup wm(scheme, u"WM"_s);
    const QPalette palette = QGuiApplication::palette();

    m_colors.activeBackground = wm.readEntry("activeBackground", palette.color(QPalette::Active, QPalette::Window));
    m_colors.activeForeground = wm.readEntry("activeForeground", palette.color(QPalette::Active, QPalette::WindowText));
    m_colors.activeBlend = wm.readEntry("activeBlend", m_colors.activeForeground);
    m_colors.activeFrame = wm.readEntry("frame", m_colors.activeBackground);
    m_colors.inactiveBackground = wm.readEntry("inactiveBackground", palette.color(QPalette::Inactive, QPalette::Window));
    m_colors.inactiveForeground = wm.readEntry("inactiveForeground", palette.color(QPalette::Disabled, QPalette::WindowText));
    m_colors.inactiveBlend = wm.readEntry("inactiveBlend", m_colors.inactiveForeground);
    m_colors.inactiveFrame = wm.readEntry("inactiveFrame", m_colors.inactiveBackground);
}

void WindowDecoration::reloadConfig()
{
    const Config old = m_config;
    readConfig();
    Q_EMIT buttonsChanged();
#ifdef KARTEN_HAVE_KDECORATION
    if (m_plugin && m_plugin->decoration && old.library == m_config.library && old.theme == m_config.theme) {
        KDecoration3::DecorationSettings *settings = m_plugin->settings.get();
        Q_EMIT settings->decorationButtonsLeftChanged(settings->decorationButtonsLeft());
        Q_EMIT settings->decorationButtonsRightChanged(settings->decorationButtonsRight());
        Q_EMIT settings->closeOnDoubleClickOnMenuChanged(settings->isCloseOnDoubleClickOnMenu());
        // The decoration reads its own settings again.
        Q_EMIT settings->reconfigured();
        return;
    }
#endif
    loadDecoration();
}

void WindowDecoration::loadDecoration()
{
    unloadDecoration();
#ifdef KARTEN_HAVE_KDECORATION
    const KPluginMetaData metaData = KPluginMetaData::findPluginById(u"org.kde.kdecoration3"_s, m_config.library);
    if (!metaData.isValid()) {
        qCWarning(lcDecoration) << "No window decoration plugin named" << m_config.library;
    } else {
        auto plugin = std::make_unique<Plugin>();
        plugin->bridge = new Bridge(this);
        plugin->settings = std::make_shared<KDecoration3::DecorationSettings>(plugin->bridge);

        // As KWin does it: the bridge is handed over in the arguments.
        QVariantMap arguments{{u"bridge"_s, QVariant::fromValue<KDecoration3::DecorationBridge *>(plugin->bridge)}};
        if (!m_config.theme.isEmpty()) {
            arguments.insert(u"theme"_s, m_config.theme);
        }
        const auto result = KPluginFactory::instantiatePlugin<KDecoration3::Decoration>(metaData, this, {arguments});
        if (!result) {
            qCWarning(lcDecoration) << "Cannot load the window decoration" << m_config.library << result.errorText;
            delete plugin->bridge;
        } else {
            KDecoration3::Decoration *decoration = result.plugin;
            plugin->decoration = decoration;
            plugin->window = plugin->bridge->m_window;
            decoration->setSettings(plugin->settings);
            decoration->create();
            // There is no compositor to synchronise the borders with the
            // window's contents: they take effect at once.
            connect(decoration, &KDecoration3::Decoration::nextStateChanged, this, [decoration](const std::shared_ptr<KDecoration3::DecorationState> &state) {
                decoration->apply(state->clone());
            });
            if (!plugin->window || !decoration->init()) {
                qCWarning(lcDecoration) << "The window decoration" << m_config.library << "could not be set up";
                delete decoration;
                delete plugin->bridge;
            } else {
                decoration->apply(decoration->nextState()->clone());
                connect(decoration, &KDecoration3::Decoration::damaged, this, [this] {
                    update();
                });
                connect(decoration, &KDecoration3::Decoration::bordersChanged, this, [this] {
                    // The window inside the borders changes size with them.
                    if (KDecoration3::DecoratedWindow *notifier = m_plugin->notifier()) {
                        Q_EMIT notifier->sizeChanged(clientSize());
                        Q_EMIT notifier->widthChanged(clientSize().width());
                        Q_EMIT notifier->heightChanged(clientSize().height());
                    }
                    Q_EMIT geometryChanged();
                });
                connect(decoration, &KDecoration3::Decoration::titleBarChanged, this, &WindowDecoration::geometryChanged);
                connect(decoration, &KDecoration3::Decoration::shadowChanged, this, &WindowDecoration::updateShadow);
                m_plugin = std::move(plugin);
                qCDebug(lcDecoration) << "Loaded the window decoration" << m_config.library << "title bar" << decoration->borderTop();
            }
        }
    }
#endif
    Q_EMIT decorationChanged();
    Q_EMIT geometryChanged();
    updateShadow();
    update();
}

void WindowDecoration::unloadDecoration()
{
#ifdef KARTEN_HAVE_KDECORATION
    if (m_plugin) {
        delete m_plugin->decoration.data();
        m_plugin->settings.reset();
        delete m_plugin->bridge;
        m_plugin.reset();
    }
#endif
}

bool WindowDecoration::isThemed() const
{
#ifdef KARTEN_HAVE_KDECORATION
    return m_plugin && m_plugin->decoration;
#else
    return false;
#endif
}

qreal WindowDecoration::titleBarHeight() const
{
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        return m_plugin->decoration->borderTop();
    }
#endif
    // About what Breeze makes of the font.
    return std::ceil(QFontMetricsF(font()).height() * 1.75);
}

QRectF WindowDecoration::titleArea() const
{
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        return m_plugin->decoration->titleBar();
    }
#endif
    return QRectF();
}

QSizeF WindowDecoration::clientSize() const
{
    QSizeF size = window() ? QSizeF(window()->size()) : QSizeF(width(), height());
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        const QMarginsF borders = m_plugin->decoration->borders();
        size.rwidth() -= borders.left() + borders.right();
        size.rheight() -= borders.top() + borders.bottom();
    }
#endif
    return size;
}

QColor WindowDecoration::backgroundColor() const
{
    return window() && window()->isActive() ? m_colors.activeBackground : m_colors.inactiveBackground;
}

QColor WindowDecoration::textColor() const
{
    return window() && window()->isActive() ? m_colors.activeForeground : m_colors.inactiveForeground;
}

QFont WindowDecoration::font() const
{
    // What Plasma's platform theme returns here is the font chosen for window titles.
    return QFontDatabase::systemFont(QFontDatabase::TitleFont);
}

QList<int> WindowDecoration::leftButtons() const
{
    return buttonsOf(m_config.buttonsLeft);
}

QList<int> WindowDecoration::rightButtons() const
{
    return buttonsOf(m_config.buttonsRight);
}

WindowDecoration::TitleBarAction WindowDecoration::doubleClickAction() const
{
    return m_config.doubleClickAction;
}

bool WindowDecoration::closeOnDoubleClickOnMenu() const
{
    return m_config.closeOnDoubleClickOnMenu;
}

const WindowDecoration::Colors &WindowDecoration::colors() const
{
    return m_colors;
}

const WindowDecoration::Config &WindowDecoration::config() const
{
    return m_config;
}

void WindowDecoration::paint(QPainter *painter)
{
#ifdef KARTEN_HAVE_KDECORATION
    if (!isThemed()) {
        return;
    }
    // Only the buttons; the rest of what the decoration would draw is
    // the title bar's background, and there the map is to show.
    const auto buttons = m_plugin->decoration->findChildren<KDecoration3::DecorationButton *>();
    for (KDecoration3::DecorationButton *button : buttons) {
        if (button->isVisible()) {
            button->paint(painter, button->geometry());
        }
    }
#else
    Q_UNUSED(painter)
#endif
}

void WindowDecoration::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        connectWindow(value.window);
    } else if (change == ItemDevicePixelRatioHasChanged) {
#ifdef KARTEN_HAVE_KDECORATION
        if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
            Q_EMIT notifier->scaleChanged();
            Q_EMIT notifier->nextScaleChanged();
        }
#endif
        updateShadow();
    }
}

void WindowDecoration::connectWindow(QQuickWindow *window)
{
    if (m_window) {
        disconnect(m_window, nullptr, this, nullptr);
    }
    m_shadow.reset();
    m_window = window;
    if (!window) {
        unloadDecoration();
        return;
    }
    m_maximized = window->windowStates() & Qt::WindowMaximized;
    connect(window, &QWindow::activeChanged, this, [this] {
#ifdef KARTEN_HAVE_KDECORATION
        if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
            Q_EMIT notifier->activeChanged(m_window->isActive());
        }
#endif
        Q_EMIT colorsChanged();
        update();
    });
    connect(window, &QWindow::windowTitleChanged, this, [this] {
#ifdef KARTEN_HAVE_KDECORATION
        if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
            Q_EMIT notifier->captionChanged(notifier->caption());
        }
#endif
    });
    connect(window, &QWindow::windowStateChanged, this, &WindowDecoration::windowStateChanged);
    auto resized = [this] {
#ifdef KARTEN_HAVE_KDECORATION
        if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
            Q_EMIT notifier->sizeChanged(clientSize());
            Q_EMIT notifier->widthChanged(clientSize().width());
            Q_EMIT notifier->heightChanged(clientSize().height());
        }
#endif
    };
    connect(window, &QWindow::widthChanged, this, resized);
    connect(window, &QWindow::heightChanged, this, resized);
    // The shadow is attached to the platform window, which exists once shown.
    connect(window, &QWindow::visibleChanged, this, &WindowDecoration::updateShadow);
    windowStateChanged();
    loadDecoration();
}

void WindowDecoration::windowStateChanged()
{
    const bool maximized = m_window && (m_window->windowStates() & Qt::WindowMaximized);
    if (maximized == m_maximized) {
        return;
    }
    m_maximized = maximized;
#ifdef KARTEN_HAVE_KDECORATION
    if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
        const Qt::Edges edges = maximized ? Qt::Edges(Qt::TopEdge | Qt::LeftEdge | Qt::RightEdge | Qt::BottomEdge) : Qt::Edges();
        Q_EMIT notifier->maximizedChanged(maximized);
        Q_EMIT notifier->maximizedHorizontallyChanged(maximized);
        Q_EMIT notifier->maximizedVerticallyChanged(maximized);
        Q_EMIT notifier->adjacentScreenEdgesChanged(edges);
    }
#endif
}

bool WindowDecoration::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == qApp) {
        switch (event->type()) {
        case QEvent::ApplicationPaletteChange:
            // Another colour scheme, or light and dark swapped.
            readColors();
#ifdef KARTEN_HAVE_KDECORATION
            if (KDecoration3::DecoratedWindow *notifier = m_plugin ? m_plugin->notifier() : nullptr) {
                Q_EMIT notifier->paletteChanged(QGuiApplication::palette());
            }
#endif
            Q_EMIT colorsChanged();
            update();
            break;
        case QEvent::ApplicationFontChange:
#ifdef KARTEN_HAVE_KDECORATION
            if (m_plugin && m_plugin->settings) {
                Q_EMIT m_plugin->settings->fontChanged(font());
            }
#endif
            Q_EMIT fontChanged();
            Q_EMIT geometryChanged();
            break;
        default:
            break;
        }
    }
    return QQuickPaintedItem::eventFilter(watched, event);
}

void WindowDecoration::updateShadow()
{
    m_shadow.reset();
    if (!m_window || !m_window->isVisible()) {
        return;
    }
    QImage image;
    QRectF topLeft, top, topRight, right, bottomRight, bottom, bottomLeft, left;
    QMargins padding;
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        if (const std::shared_ptr<KDecoration3::DecorationShadow> shadow = m_plugin->decoration->shadow()) {
            image = shadow->shadow();
            topLeft = shadow->topLeftGeometry();
            top = shadow->topGeometry();
            topRight = shadow->topRightGeometry();
            right = shadow->rightGeometry();
            bottomRight = shadow->bottomRightGeometry();
            bottom = shadow->bottomGeometry();
            bottomLeft = shadow->bottomLeftGeometry();
            left = shadow->leftGeometry();
            padding = shadow->padding().toMargins();
        }
    }
#endif
    if (image.isNull()) {
        // Cut around the middle pixel.
        const int radius = 24;
        image = plainShadow(radius);
        const qreal r = radius, s = 1;
        topLeft = QRectF(0, 0, r, r);
        top = QRectF(r, 0, s, r);
        topRight = QRectF(r + s, 0, r, r);
        right = QRectF(r + s, r, r, s);
        bottomRight = QRectF(r + s, r + s, r, r);
        bottom = QRectF(r, r + s, s, r);
        bottomLeft = QRectF(0, r + s, r, r);
        left = QRectF(0, r, r, s);
        padding = QMargins(radius, radius / 2, radius, radius * 3 / 2);
    }
    // The geometries are in logical pixels, the image may have more.
    const qreal ratio = image.devicePixelRatio();
    auto tile = [&](const QRectF &rect) {
        auto result = KWindowShadowTile::Ptr::create();
        const QRect pixels(qRound(rect.x() * ratio), qRound(rect.y() * ratio), qRound(rect.width() * ratio), qRound(rect.height() * ratio));
        QImage part = image.copy(pixels);
        part.setDevicePixelRatio(ratio);
        result->setImage(part);
        return result;
    };
    m_shadow = std::make_unique<KWindowShadow>();
    m_shadow->setTopLeftTile(tile(topLeft));
    m_shadow->setTopTile(tile(top));
    m_shadow->setTopRightTile(tile(topRight));
    m_shadow->setRightTile(tile(right));
    m_shadow->setBottomRightTile(tile(bottomRight));
    m_shadow->setBottomTile(tile(bottom));
    m_shadow->setBottomLeftTile(tile(bottomLeft));
    m_shadow->setLeftTile(tile(left));
    m_shadow->setPadding(padding);
    m_shadow->setWindow(m_window);
    if (!m_shadow->create()) {
        qCDebug(lcDecoration) << "The window shadow could not be set";
    }
}

bool WindowDecoration::buttonAt(const QPointF &position) const
{
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        const auto buttons = m_plugin->decoration->findChildren<KDecoration3::DecorationButton *>();
        return std::any_of(buttons.cbegin(), buttons.cend(), [position](const KDecoration3::DecorationButton *button) {
            return button->isVisible() && button->isEnabled() && button->type() != KDecoration3::DecorationButtonType::Spacer && button->contains(position);
        });
    }
#else
    Q_UNUSED(position)
#endif
    return false;
}

// The item's coordinates are the decoration's: both start at the window's corner.
void WindowDecoration::forwardHover(QEvent::Type type, const QPointF &position)
{
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        QHoverEvent event(type, position, mapToGlobal(position), m_lastHover);
        QCoreApplication::sendEvent(m_plugin->decoration, &event);
    }
#else
    Q_UNUSED(type)
#endif
    m_lastHover = position;
}

void WindowDecoration::forwardMouse(QMouseEvent *event)
{
#ifdef KARTEN_HAVE_KDECORATION
    if (isThemed()) {
        QMouseEvent
            forwarded(event->type(), event->position(), event->position(), event->globalPosition(), event->button(), event->buttons(), event->modifiers());
        QCoreApplication::sendEvent(m_plugin->decoration, &forwarded);
    }
#else
    Q_UNUSED(event)
#endif
}

void WindowDecoration::hoverEnterEvent(QHoverEvent *event)
{
    forwardHover(QEvent::HoverEnter, event->position());
}

void WindowDecoration::hoverMoveEvent(QHoverEvent *event)
{
    forwardHover(QEvent::HoverMove, event->position());
}

void WindowDecoration::hoverLeaveEvent(QHoverEvent *event)
{
    forwardHover(QEvent::HoverLeave, event->position());
}

// Presses beside the buttons are left to the title bar below, which moves the window.
void WindowDecoration::mousePressEvent(QMouseEvent *event)
{
    if (!buttonAt(event->position())) {
        event->ignore();
        return;
    }
    forwardMouse(event);
    event->accept();
}

void WindowDecoration::mouseMoveEvent(QMouseEvent *event)
{
    forwardMouse(event);
    // The decoration only follows the pointer through hover events.
    forwardHover(QEvent::HoverMove, event->position());
}

void WindowDecoration::mouseReleaseEvent(QMouseEvent *event)
{
    forwardMouse(event);
}

// A button sees a double click as two clicks, as in KWin.
void WindowDecoration::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!buttonAt(event->position())) {
        event->ignore();
        return;
    }
    QMouseEvent press(QEvent::MouseButtonPress,
                      event->position(),
                      event->scenePosition(),
                      event->globalPosition(),
                      event->button(),
                      event->buttons(),
                      event->modifiers());
    forwardMouse(&press);
    event->accept();
}

void WindowDecoration::mouseUngrabEvent()
{
    forwardHover(QEvent::HoverLeave, m_lastHover);
}
