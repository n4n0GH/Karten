// SPDX-FileCopyrightText: 2026 Karten contributors
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Effects
import QtQuick.Window
import org.kde.kirigami as Kirigami

import io.github.n4n0gh.karten

/// The title bar of the main window when Karten draws it itself: the map
/// reaches up behind it, blurred, under the window title and the buttons of
/// the user's window decoration (see WindowDecoration).
Item {
    id: root

    /// What shows through, blurred: the map. It has to start at the
    /// window's top left corner, as the title bar does.
    property Item backdrop: null

    readonly property Window window: Window.window as Window
    readonly property bool maximized: window !== null && window.visibility === Window.Maximized

    function toggleMaximized(): void {
        if (maximized) {
            window.showNormal();
        } else {
            window.showMaximized();
        }
    }

    implicitHeight: decoration.titleBarHeight

    // --- Background ---
    ShaderEffectSource {
        id: backdropSource
        sourceItem: root.backdrop
        sourceRect: Qt.rect(0, 0, root.width, root.height)
        visible: false
    }
    MultiEffect {
        anchors.fill: parent
        visible: root.backdrop !== null
        source: backdropSource
        // Blurring within the strip only: at its edges the map is taken as
        // going on as it is, rather than fading out.
        autoPaddingEnabled: false
        blurEnabled: true
        blur: 1
        blurMax: 48
    }
    // The colour scheme's title bar colour over it, enough to read the title on any map.
    Rectangle {
        anchors.fill: parent
        color: decoration.backgroundColor
        opacity: root.backdrop !== null ? 0.65 : 1
        Behavior on color {
            ColorAnimation {
                duration: Kirigami.Units.shortDuration
            }
        }
    }

    // --- Moving the window, as on a title bar of the system ---
    // A mouse area rather than pointer handlers, which takes the press, so
    // that the map below does not move too. Pointer handlers below still see
    // the press and the dragging map's would take it over, were that not
    // prevented. The buttons are above it.
    MouseArea {
        id: moveArea

        property point pressedAt
        property bool moving: false

        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        preventStealing: true
        onPressed: mouse => {
            pressedAt = Qt.point(mouse.x, mouse.y);
            moving = false;
        }
        onPositionChanged: mouse => {
            if (moving || !(mouse.buttons & Qt.LeftButton)) {
                return;
            }
            if (Math.hypot(mouse.x - pressedAt.x, mouse.y - pressedAt.y) >= Application.styleHints.startDragDistance) {
                moving = true;
                root.window.startSystemMove();
            }
        }
        onClicked: mouse => {
            if (mouse.button === Qt.RightButton) {
                windowMenu.popup(root, mouse.x, mouse.y);
            }
        }
        onDoubleClicked: mouse => {
            if (mouse.button !== Qt.LeftButton) {
                return;
            }
            switch (decoration.doubleClickAction) {
            case WindowDecoration.Maximize:
                root.toggleMaximized();
                break;
            case WindowDecoration.Minimize:
                root.window.showMinimized();
                break;
            case WindowDecoration.Close:
                root.window.close();
                break;
            }
        }
        // Nor does the wheel zoom the map from here.
        onWheel: wheel => wheel.accepted = true
    }
    HoverHandler {
        id: hover
    }

    // --- Title ---
    QQC2.Label {
        id: title

        /// The room the buttons leave.
        readonly property rect area: decoration.themed
            ? decoration.titleArea
            : Qt.rect(leftButtons.x + leftButtons.width + Kirigami.Units.largeSpacing, 0,
                      rightButtons.x - leftButtons.x - leftButtons.width - Kirigami.Units.largeSpacing * 2, root.height)
        readonly property real textWidth: Math.ceil(metrics.advanceWidth)

        // In the middle of the window where there is room, as decorations
        // usually do; otherwise as far to the side as the buttons allow.
        x: {
            const centred = (root.width - textWidth) / 2;
            return centred >= area.x && centred + textWidth <= area.x + area.width ? centred : area.x;
        }
        // The decoration's area may leave out a margin at the top; the
        // title sits in the middle of the whole bar.
        width: Math.max(0, Math.min(textWidth, area.width))
        height: root.height
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        // As Qt names an untitled window to the window manager.
        text: root.window && root.window.title.length > 0 ? root.window.title : Application.displayName
        font: decoration.font
        color: decoration.textColor

        TextMetrics {
            id: metrics
            font: title.font
            text: title.text
        }
    }

    // --- Buttons ---
    WindowDecoration {
        id: decoration
        anchors.fill: parent
        onWindowMenuRequested: rect => windowMenu.popup(root, rect.x, rect.y + rect.height)
        onToolTipRequested: text => {
            toolTip.text = text;
            toolTip.x = hover.point.position.x;
            toolTip.visible = true;
        }
        onToolTipHidden: toolTip.visible = false
    }
    QQC2.ToolTip {
        id: toolTip
        y: root.height
        delay: Kirigami.Units.toolTipDelay
    }

    // Buttons of Karten's own where the decoration's plugin cannot draw
    // them, in the order chosen in Plasma's settings.
    component OwnButton: QQC2.ToolButton {
        id: button
        required property int modelData
        readonly property bool spacer: modelData === WindowDecoration.Spacer

        anchors.verticalCenter: parent.verticalCenter
        enabled: !spacer
        opacity: spacer ? 0 : 1
        display: QQC2.AbstractButton.IconOnly
        icon.color: decoration.textColor
        icon.name: {
            switch (modelData) {
            case WindowDecoration.MenuButton:
                return "io.github.n4n0gh.karten";
            case WindowDecoration.MinimizeButton:
                return "window-minimize-symbolic";
            case WindowDecoration.MaximizeButton:
                return root.maximized ? "window-restore-symbolic" : "window-maximize-symbolic";
            case WindowDecoration.CloseButton:
                return "window-close-symbolic";
            }
            return "";
        }
        text: {
            switch (modelData) {
            case WindowDecoration.MenuButton:
                return i18nc("@action:button window menu", "Menu");
            case WindowDecoration.MinimizeButton:
                return i18nc("@action:button", "Minimize");
            case WindowDecoration.MaximizeButton:
                return root.maximized ? i18nc("@action:button", "Restore") : i18nc("@action:button", "Maximize");
            case WindowDecoration.CloseButton:
                return i18nc("@action:button", "Close");
            }
            return "";
        }
        onClicked: {
            switch (modelData) {
            case WindowDecoration.MenuButton:
                windowMenu.popup(button, 0, button.height);
                break;
            case WindowDecoration.MinimizeButton:
                root.window.showMinimized();
                break;
            case WindowDecoration.MaximizeButton:
                root.toggleMaximized();
                break;
            case WindowDecoration.CloseButton:
                root.window.close();
                break;
            }
        }
        onDoubleClicked: if (modelData === WindowDecoration.MenuButton && decoration.closeOnDoubleClickOnMenu) {
            root.window.close();
        }
        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered && !spacer
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
    }
    Row {
        id: leftButtons
        x: Kirigami.Units.smallSpacing
        height: parent.height
        visible: !decoration.themed
        Repeater {
            model: decoration.themed ? [] : decoration.leftButtons
            OwnButton {}
        }
    }
    Row {
        id: rightButtons
        x: parent.width - width - Kirigami.Units.smallSpacing
        height: parent.height
        visible: !decoration.themed
        Repeater {
            model: decoration.themed ? [] : decoration.rightButtons
            OwnButton {}
        }
    }

    // What KWin's window menu offers that applies to Karten's window.
    QQC2.Menu {
        id: windowMenu
        QQC2.MenuItem {
            text: i18nc("@action:inmenu", "Minimize")
            icon.name: "window-minimize-symbolic"
            onTriggered: root.window.showMinimized()
        }
        QQC2.MenuItem {
            text: root.maximized ? i18nc("@action:inmenu", "Restore") : i18nc("@action:inmenu", "Maximize")
            icon.name: root.maximized ? "window-restore-symbolic" : "window-maximize-symbolic"
            onTriggered: root.toggleMaximized()
        }
        QQC2.MenuSeparator {}
        QQC2.MenuItem {
            text: i18nc("@action:inmenu", "Close")
            icon.name: "window-close-symbolic"
            onTriggered: root.window.close()
        }
    }
}
