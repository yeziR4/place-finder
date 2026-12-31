import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

// Place Finder has two pages.
//
//   Regions: pick a region, see what the OSM registry on Logos records for
//            it, and get its map.
//   Search:  type a name and find places in the map that is loaded.
//
// Everything about regions and map files comes from the `osm` module through
// this app's backend.
Rectangle {
    id: root

    readonly property var backend: logos.module("place_finder")
    property bool ready: false

    readonly property bool sdkReady: backend ? backend.sdkReady : false
    readonly property string lastError: backend ? backend.lastError : ""
    readonly property string stage: backend ? backend.stage : "idle"
    readonly property string progressText: backend ? backend.progressText : ""
    readonly property string loadedRegion: backend ? backend.loadedRegion : ""
    readonly property int placesCount: backend ? backend.placesCount : 0
    readonly property bool working: stage === "fetching" || stage === "scanning"

    readonly property var regions: {
        if (!backend || !backend.regionsJson) return []
        try { return JSON.parse(backend.regionsJson) } catch (e) { return [] }
    }
    readonly property var resolved: {
        if (!backend || !backend.resolvedJson) return null
        try { return JSON.parse(backend.resolvedJson) } catch (e) { return null }
    }

    // Regions page state.
    property string selectedPath: ""
    property bool busy: false
    property string callError: ""
    property bool browsing: true
    // The region whose map was asked for, until it is loaded or given up on.
    property string requestedPath: ""

    // Search page state.
    property var results: []
    property int searchSerial: 0
    property bool searched: false

    // Regions whose name or path contains the filter text.
    readonly property var shownRegions: {
        var q = filterField.text.trim().toLowerCase()
        if (q.length === 0) return regions
        return regions.filter(function (r) {
            return r.name.toLowerCase().indexOf(q) >= 0
                || r.path.toLowerCase().indexOf(q) >= 0
        })
    }

    // The map that was asked for has been read: go to the search page.
    onStageChanged: {
        if (stage === "fetching" || stage === "scanning") return
        var wanted = requestedPath
        requestedPath = ""
        // Only move on if the map that was asked for is the one now loaded;
        // after a failure the page stays put and shows the error.
        if (stage === "ready" && wanted.length > 0 && loadedRegion === wanted) {
            results = []
            searched = false
            queryField.text = ""
            browsing = false
        }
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

    function openSelected() {
        if (!backend || working || selectedPath.length === 0) return
        callError = ""
        var path = selectedPath
        logos.watch(backend.openMap(path), function (value) {
            if (String(value).length > 0) return // refused; the error is shown
            if (root.stage === "ready" && root.loadedRegion === path) {
                // Already read by the time the answer came back.
                root.results = []
                root.searched = false
                queryField.text = ""
                root.browsing = false
            } else {
                root.requestedPath = path
            }
        }, function (error) {
            root.callError = String(error)
        })
    }

    function cancelWork() {
        if (!backend) return
        logos.watch(backend.cancel(), function (value) {}, function (error) {
            root.callError = String(error)
        })
    }

    function runSearch() {
        if (!backend) return
        var q = queryField.text.trim()
        var serial = ++searchSerial
        if (q.length === 0) {
            results = []
            searched = false
            return
        }
        logos.watch(backend.searchPlaces(q), function (value) {
            if (serial !== root.searchSerial) return // a newer search is out
            try { root.results = JSON.parse(String(value)) } catch (e) { root.results = [] }
            root.searched = true
        }, function (error) {
            root.callError = String(error)
        })
    }

    // Geofabrik versions are dates written as YYYYMMDD.
    function prettyVersion(v) {
        var s = String(v)
        if (s.length !== 8) return s
        return s.substring(0, 4) + "-" + s.substring(4, 6) + "-" + s.substring(6, 8)
    }

    function coordinates(place) {
        return Number(place.lat).toFixed(5) + ", " + Number(place.lon).toFixed(5)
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

    Timer {
        id: searchDelay
        interval: 200
        onTriggered: root.runSearch()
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
                    : root.browsing ? qsTr("%1 regions in the registry's set").arg(root.regions.length)
                    : qsTr("%1 places in %2").arg(root.placesCount).arg(root.loadedRegion)
        }

        LogosText {
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.callError.length > 0 ? root.callError : root.lastError
            textFormat: Text.PlainText
            color: "#c0392b"
            wrapMode: Text.Wrap
        }

        // ------------------------------------------------------------ Regions
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.browsing
            spacing: Theme.spacing.medium

            LogosTextField {
                id: filterField
                Layout.fillWidth: true
                Layout.maximumWidth: Theme.layouts.form.maximumWidth
                placeholderText: qsTr("Filter regions, for example \"kenya\" or \"us/\"")
                enabled: root.sdkReady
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

            LogosText {
                Layout.fillWidth: true
                visible: root.working && root.progressText.length > 0
                text: root.progressText
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                LogosButton {
                    text: qsTr("Get this map and search it")
                    variant: LogosButton.Variant.Primary
                    visible: !root.working
                    enabled: !root.busy && root.resolved !== null && root.resolved.registered === true
                             && root.resolved.region === root.selectedPath
                    onClicked: root.openSelected()
                }
                LogosButton {
                    text: qsTr("Cancel")
                    visible: root.working
                    onClicked: root.cancelWork()
                }
                LogosButton {
                    text: qsTr("Back to %1").arg(root.loadedRegion)
                    visible: !root.working && root.loadedRegion.length > 0
                    onClicked: root.browsing = false
                }
                Item { Layout.fillWidth: true }
            }
        }

        // ------------------------------------------------------------- Search
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !root.browsing
            spacing: Theme.spacing.medium

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                LogosTextField {
                    id: queryField
                    Layout.fillWidth: true
                    Layout.preferredWidth: 0
                    placeholderText: qsTr("Name of a town, village or neighbourhood")
                    onTextChanged: searchDelay.restart()
                }
                LogosButton {
                    text: qsTr("Change region")
                    onClicked: root.browsing = true
                }
            }

            LogosText {
                Layout.fillWidth: true
                visible: root.searched && root.results.length === 0
                text: qsTr("No place with that name in %1").arg(root.loadedRegion)
                textFormat: Text.PlainText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }

            ListView {
                id: resultList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: root.results
                spacing: 2

                delegate: Rectangle {
                    id: hit
                    required property var modelData
                    width: resultList.width
                    height: hitLayout.implicitHeight + Theme.spacing.medium
                    radius: 6
                    color: "transparent"

                    ColumnLayout {
                        id: hitLayout
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: Theme.spacing.medium
                        anchors.rightMargin: Theme.spacing.medium
                        spacing: 2

                        LogosText {
                            Layout.fillWidth: true
                            text: hit.modelData.name_en.length > 0
                                  && hit.modelData.name_en !== hit.modelData.name
                                  ? hit.modelData.name + " (" + hit.modelData.name_en + ")"
                                  : hit.modelData.name
                            textFormat: Text.PlainText
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        LogosText {
                            Layout.fillWidth: true
                            text: hit.modelData.kind + "  ·  " + root.coordinates(hit.modelData)
                            textFormat: Text.PlainText
                            color: Theme.palette.textSecondary
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
