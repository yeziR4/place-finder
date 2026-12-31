import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

// Place Finder, first screen: pick a region and see what the OSM registry on
// Logos records for it. Everything shown comes from the `osm` module through
// this app's backend.
Rectangle {
    id: root

    readonly property var backend: logos.module("place_finder")
    property bool ready: false

    readonly property bool sdkReady: backend ? backend.sdkReady : false
    readonly property string lastError: backend ? backend.lastError : ""
    readonly property var regions: {
        if (!backend || !backend.regionsJson) return []
        try { return JSON.parse(backend.regionsJson) } catch (e) { return [] }
    }
    readonly property var resolved: {
        if (!backend || !backend.resolvedJson) return null
        try { return JSON.parse(backend.resolvedJson) } catch (e) { return null }
    }

    property string selectedPath: ""
    property bool busy: false
    property string callError: ""

    // Regions whose name or path contains the filter text.
    readonly property var shownRegions: {
        var q = filterField.text.trim().toLowerCase()
        if (q.length === 0) return regions
        return regions.filter(function (r) {
            return r.name.toLowerCase().indexOf(q) >= 0
                || r.path.toLowerCase().indexOf(q) >= 0
        })
    }

    function pick(path) {
        if (!backend || busy) return
        selectedPath = path
        busy = true
        callError = ""
        logos.watch(backend.resolveRegion(path), function (value) {
            root.busy = false
        }, function (error) {
            root.busy = false
            root.callError = String(error)
        })
    }

    // Geofabrik versions are dates written as YYYYMMDD.
    function prettyVersion(v) {
        var s = String(v)
        if (s.length !== 8) return s
        return s.substring(0, 4) + "-" + s.substring(4, 6) + "-" + s.substring(6, 8)
    }

    color: Theme.palette.background

    Connections {
        target: logos
        function onViewModuleReadyChanged(moduleName, isReady) {
            if (moduleName === "place_finder")
                root.ready = isReady && root.backend !== null
        }
    }
    Component.onCompleted: {
        root.ready = root.backend !== null && logos.isViewModuleReady("place_finder")
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.pageMargin(root.width)
        spacing: Theme.spacing.medium

        LogosPageHeader {
            Layout.fillWidth: true
            title: qsTr("Place Finder")
            subtitle: !root.ready ? qsTr("Connecting...")
                    : !root.sdkReady ? qsTr("Waiting for the map registry")
                    : qsTr("%1 regions in the registry's set").arg(root.regions.length)
        }

        LogosTextField {
            id: filterField
            Layout.fillWidth: true
            Layout.maximumWidth: Theme.layouts.form.maximumWidth
            placeholderText: qsTr("Filter regions, for example \"kenya\" or \"us/\"")
            enabled: root.sdkReady
        }

        LogosText {
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.callError.length > 0 ? root.callError : root.lastError
            textFormat: Text.PlainText
            color: "#c0392b"
            wrapMode: Text.Wrap
        }

        ListView {
            id: regionList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.shownRegions
            spacing: 2

            delegate: Rectangle {
                id: row
                required property var modelData
                width: regionList.width
                height: rowLayout.implicitHeight + Theme.spacing.medium
                radius: 6
                color: modelData.path === root.selectedPath
                       ? Qt.rgba(0.5, 0.5, 0.5, 0.25)
                       : (rowMouse.containsMouse ? Qt.rgba(0.5, 0.5, 0.5, 0.12) : "transparent")

                RowLayout {
                    id: rowLayout
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Theme.spacing.medium
                    anchors.rightMargin: Theme.spacing.medium
                    spacing: Theme.spacing.medium

                    LogosText {
                        Layout.fillWidth: true
                        text: row.modelData.name
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                    LogosText {
                        text: row.modelData.path
                        textFormat: Text.PlainText
                        color: Theme.palette.textSecondary
                    }
                }

                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.pick(row.modelData.path)
                }
            }
        }

        // What the registry records for the picked region.
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.selectedPath.length > 0
            spacing: Theme.spacing.medium / 2

            LogosText {
                Layout.fillWidth: true
                text: root.busy ? qsTr("Asking the registry about %1...").arg(root.selectedPath)
                    : root.resolved === null ? ""
                    : root.resolved.registered
                        ? qsTr("%1 has a verified copy on Logos").arg(root.resolved.region)
                        : qsTr("Nobody hosts %1 on Logos yet").arg(root.resolved.region)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.bold: true
            }

            LogosText {
                Layout.fillWidth: true
                visible: !root.busy && root.resolved !== null && root.resolved.registered
                         && root.resolved.latest
                text: visible
                      ? qsTr("Map data of %1, hosted %2 time(s) by %3 host(s)")
                            .arg(root.prettyVersion(root.resolved.latest.version))
                            .arg(root.resolved.mirrors)
                            .arg(root.resolved.registrars)
                      : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }

            LogosText {
                Layout.fillWidth: true
                visible: !root.busy && root.resolved !== null && root.resolved.registered
                         && root.resolved.latest
                text: visible
                      ? qsTr("Content address: %1\nChecksum (MD5): %2")
                            .arg(root.resolved.latest.cid)
                            .arg(root.resolved.latest.checksum)
                      : ""
                textFormat: Text.PlainText
                color: Theme.palette.textSecondary
                wrapMode: Text.WrapAnywhere
            }
        }
    }
}
