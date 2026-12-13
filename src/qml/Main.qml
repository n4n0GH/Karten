// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

import QtCore
import QtQuick
import org.kde.coreaddons as Core
import org.kde.kirigami as Kirigami

import io.github.n4n0gh.karten

Kirigami.ApplicationWindow {
    id: root

    /// The place Karten was started to show, or an empty map: see MapPage.
    property var link: ({})

    width: Kirigami.Units.gridUnit * 64
    height: Kirigami.Units.gridUnit * 40
    minimumWidth: Kirigami.Units.gridUnit * 20
    minimumHeight: Kirigami.Units.gridUnit * 22

    // Karten's own title bar, over the map: see TitleBar.
    flags: Preferences.clientSideDecorationsInEffect ? (Qt.Window | Qt.FramelessWindowHint) : Qt.Window
    readonly property bool resizableEdges: Preferences.clientSideDecorationsInEffect && visibility !== Window.Maximized && visibility !== Window.FullScreen

    // The map is the whole window; its controls float on top of it.
    pageStack.globalToolBar.style: Kirigami.ApplicationHeaderStyle.None
    pageStack.columnView.columnResizeMode: Kirigami.ColumnView.SingleColumn
    pageStack.initialPage: MapPage {
        id: mapPage
        link: root.link
        titleBarHeight: titleBar.item ? (titleBar.item as TitleBar).height : 0
        onOfflineMapsRequested: root.pageStack.pushDialogLayer(offlinePage, {}, {
            title: i18nc("@title:window", "Offline Maps"),
            width: Kirigami.Units.gridUnit * 30,
            height: Kirigami.Units.gridUnit * 28
        })
        onSettingsRequested: root.pageStack.pushDialogLayer(settingsPage, {}, {
            title: i18nc("@title:window", "Settings"),
            width: Kirigami.Units.gridUnit * 34,
            height: Kirigami.Units.gridUnit * 34
        })
        onAboutRequested: root.pageStack.pushDialogLayer(aboutPage, {}, {
            title: i18nc("@title:window", "About Karten"),
            width: Kirigami.Units.gridUnit * 30,
            height: Kirigami.Units.gridUnit * 34
        })
    }

    Loader {
        id: titleBar
        z: 1
        anchors.left: parent.left
        anchors.right: parent.right
        active: Preferences.clientSideDecorationsInEffect
        sourceComponent: TitleBar {
            backdrop: mapPage.map
        }
    }

    // Without a frame from the window manager, the window is resized at its
    // edges, inside. Corners take a little more room, to be easier to hit.
    Repeater {
        model: root.resizableEdges ? [
            {edges: Qt.TopEdge | Qt.LeftEdge, cursor: Qt.SizeFDiagCursor},
            {edges: Qt.TopEdge, cursor: Qt.SizeVerCursor},
            {edges: Qt.TopEdge | Qt.RightEdge, cursor: Qt.SizeBDiagCursor},
            {edges: Qt.RightEdge, cursor: Qt.SizeHorCursor},
            {edges: Qt.BottomEdge | Qt.RightEdge, cursor: Qt.SizeFDiagCursor},
            {edges: Qt.BottomEdge, cursor: Qt.SizeVerCursor},
            {edges: Qt.BottomEdge | Qt.LeftEdge, cursor: Qt.SizeBDiagCursor},
            {edges: Qt.LeftEdge, cursor: Qt.SizeHorCursor}
        ] : []
        MouseArea {
            required property var modelData
            readonly property int edges: modelData.edges
            readonly property real edge: Kirigami.Units.smallSpacing
            readonly property real corner: edge * 2
            readonly property bool horizontal: edges & (Qt.LeftEdge | Qt.RightEdge)
            readonly property bool vertical: edges & (Qt.TopEdge | Qt.BottomEdge)

            parent: root.contentItem
            z: 2
            x: edges & Qt.LeftEdge ? 0 : edges & Qt.RightEdge ? root.width - width : corner
            y: edges & Qt.TopEdge ? 0 : edges & Qt.BottomEdge ? root.height - height : corner
            width: horizontal ? (vertical ? corner : edge) : root.width - corner * 2
            height: vertical ? (horizontal ? corner : edge) : root.height - corner * 2
            cursorShape: modelData.cursor
            onPressed: root.startSystemResize(edges)
        }
    }

    Settings {
        category: "Window"
        property alias width: root.width
        property alias height: root.height
    }

    Component {
        id: offlinePage
        OfflinePage {
            id: offline
            onDownloadRequested: {
                offline.Kirigami.PageStack.closeDialog();
                mapPage.openDownloadDialog();
            }
        }
    }

    Component {
        id: settingsPage
        SettingsPage {}
    }

    Component {
        id: aboutPage
        Kirigami.AboutPage {
            aboutData: Core.AboutData
        }
    }

    Connections {
        target: Roadbook
        function onNotice(message: string): void {
            root.showPassiveNotification(message, "long");
        }
    }

    Connections {
        target: OfflineManager
        function onCompleted(message: string): void {
            root.showPassiveNotification(message);
        }
        function onFailed(message: string): void {
            root.showPassiveNotification(message, "long");
        }
    }
}
