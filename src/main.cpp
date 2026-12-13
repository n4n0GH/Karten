// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "appearance.h"
#include "desktopcolors.h"
#include "geocoder.h"
#include "geouri.h"
#include "karten-version.h"
#include "network.h"
#include "offlinemanager.h"
#include "roadbook.h"
#include "routecontroller.h"
#include "tileserver.h"
#include "tilestore.h"

#include <KAboutData>
#include <KColorSchemeManager>
#include <KLocalizedQmlContext>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

/// In a Flatpak, some of the host's settings, which KDE's libraries would
/// not find in the sandbox. Flatpak sets XDG_CONFIG_DIRS anew, so folders
/// put there are read below the sandbox's own configuration:
///
/// - the settings of Plasma's global theme (the icon theme, say), in
///   "kdedefaults" in the host's configuration folder, which Plasma lists
///   in XDG_CONFIG_DIRS; without it they draw Breeze's icons;
/// - what the window decorations read (see WindowDecoration): kwinrc and the
///   settings of the decorations that come with Karten. They are linked
///   from a folder of their own, which goes first, so that they win over
///   the global theme's defaults as on the host.
///
/// The manifest lets these be read. Flatpak mounts single files as they are
/// when Karten starts, so changes to them apply at the next start.
static void hostSettingsInFlatpak()
{
    if (!QFile::exists(u"/.flatpak-info"_s)) {
        return;
    }
    // Flatpak says where the host has its configuration; the sandbox's own is elsewhere.
    QString config = qEnvironmentVariable("HOST_XDG_CONFIG_HOME");
    if (config.isEmpty()) {
        config = QDir::homePath() + u"/.config"_s;
    }
    QStringList dirs = qEnvironmentVariable("XDG_CONFIG_DIRS").split(u':', Qt::SkipEmptyParts);
    if (dirs.isEmpty()) {
        dirs.append(u"/etc/xdg"_s);
    }

    const QString defaults = config + u"/kdedefaults"_s;
    if (QDir(defaults).exists()) {
        dirs.removeAll(defaults);
        dirs.prepend(defaults);
    }

    QString cache = qEnvironmentVariable("XDG_CACHE_HOME");
    if (cache.isEmpty()) {
        cache = QDir::homePath() + u"/.cache"_s;
    }
    const QString linked = cache + u"/karten/host-config"_s;
    QDir(linked).removeRecursively();
    if (QDir().mkpath(linked)) {
        for (const QString &name : {u"kwinrc"_s, u"breezerc"_s, u"hellorc"_s}) {
            if (QFile::exists(config + u'/' + name)) {
                QFile::link(config + u'/' + name, linked + u'/' + name);
            }
        }
        dirs.removeAll(linked);
        dirs.prepend(linked);
    }
    qputenv("XDG_CONFIG_DIRS", dirs.join(u':').toLocal8Bit());
}

int main(int argc, char **argv)
{
    hostSettingsInFlatpak();

    // MapLibre draws with OpenGL, and its plugin asks for rendering on the
    // main thread rather than on Qt's separate render thread.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    if (qEnvironmentVariableIsEmpty("QSG_RENDER_LOOP")) {
        qputenv("QSG_RENDER_LOOP", "basic");
    }

    // QApplication rather than QGuiApplication: the desktop style draws with widgets.
    QApplication app(argc, argv);
    // Where MapLibre's map plugin was found when Karten was built. This only
    // matters when it is not installed alongside Qt's own plugins.
    if (QDir(QStringLiteral(KARTEN_MAPLIBRE_PLUGIN_PATH "/geoservices")).exists()) {
        QCoreApplication::addLibraryPath(QStringLiteral(KARTEN_MAPLIBRE_PLUGIN_PATH));
    }
    KLocalizedString::setApplicationDomain("karten");

    KAboutData about(u"karten"_s,
                     i18nc("@title", "Karten"),
                     QStringLiteral(KARTEN_VERSION_STRING),
                     i18nc("@info", "Maps and route planning that also work offline"),
                     KAboutLicense::GPL_V3,
                     i18nc("@info:credit", "© 2026 Karten contributors"));
    about.setLicense(KAboutLicense::GPL_V3, KAboutLicense::OrLaterVersions);
    about.setDesktopFileName(u"io.github.n4n0gh.karten"_s);
    about.setHomepage(u"https://github.com/n4n0gh/karten"_s);
    about.setBugAddress("https://github.com/n4n0gh/karten/issues");
    about.setOtherText(i18nc("@info",
                             "Map data © OpenStreetMap contributors, available under the Open Database License. "
                             "The map is provided by OpenFreeMap and drawn by MapLibre. "
                             "Offline routing data is built from extracts provided by Geofabrik."));
    KAboutData::setApplicationData(about);

    // A place to show can be given as a link, which is how other programs
    // ask for the map of one: see GeoUri.
    QCommandLineParser parser;
    about.setupCommandLine(&parser);
    parser.addPositionalArgument(u"place"_s, i18nc("@info:shell", "A place to show, as a geo: link such as geo:52.52,13.40"), u"[geo:…]"_s);
    parser.process(app);
    about.processCommandLine(&parser);
    QVariantMap link;
    if (const QStringList places = parser.positionalArguments(); !places.isEmpty()) {
        if (const std::optional<GeoUri> uri = GeoUri::parse(places.first())) {
            link = {
                {u"latitude"_s, uri->position.lat},
                {u"longitude"_s, uri->position.lon},
                {u"positioned"_s, uri->hasPosition()},
                {u"zoom"_s, uri->zoom},
                {u"title"_s, uri->label},
                {u"query"_s, uri->query},
            };
        } else {
            qWarning("Not a geo: link that names a place: %s", qPrintable(places.first()));
        }
    }
    QGuiApplication::setWindowIcon(QIcon::fromTheme(u"io.github.n4n0gh.karten"_s, QIcon::fromTheme(u"map-globe"_s)));

    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(u"org.kde.desktop"_s);
    }

    // Applies the light or dark colours chosen in the settings, if any.
    KColorSchemeManager::instance();
    // In a Flatpak, the colours of the desktop as they change.
    DesktopColors desktopColors(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    desktopColors.setFollowed(Appearance().scheme() == Appearance::FollowSystem);

    const QString dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dataDirectory);
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));

    TileStore store;
    if (!store.open(dataDirectory + u"/tiles.sqlite"_s)) {
        qCritical("Cannot open the tile database: %s", qPrintable(store.errorString()));
        return 1;
    }
    store.pruneCache(10000); // roughly 400 MB of map that was only looked at

    TileServer server(&store);
    if (!server.listen()) {
        qCritical("Cannot start the local tile server");
        return 1;
    }
    OfflineManager offline(&store, &server);
    Geocoder geocoder(&offline);
    RouteController routes(&offline);
    Roadbook roadbook(&routes, &server);

    QQmlApplicationEngine engine;
    const std::unique_ptr<QQmlNetworkAccessManagerFactory> networkFactory(Network::qmlFactory());
    engine.setNetworkAccessManagerFactory(networkFactory.get());
    KLocalization::setupLocalizedContext(&engine);
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        [] {
            QCoreApplication::exit(1);
        },
        Qt::QueuedConnection);
    engine.setInitialProperties({{u"link"_s, link}});
    engine.loadFromModule("io.github.n4n0gh.karten", "Main");

    return app.exec();
}
