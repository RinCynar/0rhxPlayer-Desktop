import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import rhx.ui 1.0
import rhx.theme 1.0
import rhx.audio 1.0
import rhx.i18n 1.0

Item {
    id: root
    objectName: "equalizerView"

    readonly property var bandFrequencies: [
        { label: "31 Hz", freq: 31.25 },
        { label: "62 Hz", freq: 62.5 },
        { label: "125 Hz", freq: 125.0 },
        { label: "250 Hz", freq: 250.0 },
        { label: "500 Hz", freq: 500.0 },
        { label: "1 kHz", freq: 1000.0 },
        { label: "2 kHz", freq: 2000.0 },
        { label: "4 kHz", freq: 4000.0 },
        { label: "8 kHz", freq: 8000.0 },
        { label: "16 kHz", freq: 16000.0 }
    ]

    readonly property var presetNames: [
        "Flat", "Rock", "Pop", "Classical", "Bass Boost", "Vocal", "Electronic", "Jazz"
    ]

    function getPresetDisplayName(name) {
        if (name === "Flat") return qsTr("Flat");
        if (name === "Rock") return qsTr("Rock");
        if (name === "Pop") return qsTr("Pop");
        if (name === "Classical") return qsTr("Classical");
        if (name === "Bass Boost") return qsTr("Bass Boost");
        if (name === "Vocal") return qsTr("Vocal");
        if (name === "Electronic") return qsTr("Electronic");
        if (name === "Jazz") return qsTr("Jazz");
        if (name === "Custom") return qsTr("Custom");
        return name;
    }

    function formatDb(val) {
        if (Math.abs(val) < 0.05) return "0.0 dB";
        return (val > 0 ? "+" : "") + Number(val).toFixed(1) + " dB";
    }

    function formatFreq(hz) {
        var f = Math.max(20, Math.min(20000, hz));
        if (f >= 1000) {
            var khz = f / 1000.0;
            if (khz >= 10) return Math.round(khz) + " kHz";
            return Number(khz).toFixed(1) + " kHz";
        }
        return Math.round(f) + " Hz";
    }

    // Logarithmic mapping: slider position 0..1 -> frequency 20..20000 Hz
    function sliderToFreq(pos) {
        var p = Math.max(0.0, Math.min(1.0, pos));
        return 20.0 * Math.pow(1000.0, p);
    }

    function freqToSlider(hz) {
        var f = Math.max(20.0, Math.min(20000.0, hz));
        return Math.log(f / 20.0) / Math.log(1000.0);
    }

    // Q mapping: slider position 0..1 -> Q 0.1..10
    function sliderToQ(pos) {
        var p = Math.max(0.0, Math.min(1.0, pos));
        return 0.1 + p * 9.9;
    }

    function qToSlider(q) {
        var v = Math.max(0.1, Math.min(10.0, q));
        return (v - 0.1) / 9.9;
    }

    // Toast message for import/export feedback
    property string toastMessage: ""

    Timer {
        id: toastTimer
        interval: 3000
        onTriggered: root.toastMessage = ""
    }

    function showToast(msg) {
        toastMessage = msg;
        toastTimer.restart();
    }

    // Output device list model for the selector (refreshed on device changes)
    readonly property var deviceModel: {
        var list = [];
        var devs = AudioEngine.outputDevices;
        for (var i = 0; i < devs.length; i++) {
            list.push({ value: devs[i], label: devs[i] });
        }
        return list;
    }

    Connections {
        target: AudioEngine
        function onOutputDevicesChanged() {
            deviceCombo.model = root.deviceModel;
        }
        function onSelectedDeviceChanged() {
            deviceCombo.currentValue = AudioEngine.selectedDevice;
        }
    }

    // Import EQ configuration file dialog
    FileDialog {
        id: importDialog
        title: qsTr("Import EQ Configuration")
        nameFilters: [qsTr("EQ Configuration (*.json)"), qsTr("All Files (*.*)")]
        onAccepted: {
            var path = selectedFile.toString();
            if (path.indexOf("file:///") === 0) {
                path = path.substring(8);
            } else if (path.indexOf("file://") === 0) {
                path = path.substring(7);
            }
            var ok = AudioEngine.importEqFromFile(path);
            if (ok) {
                showToast(I18n.t("eqImportSuccess"));
            } else {
                showToast(I18n.t("eqImportError"));
            }
        }
    }

    // Export EQ configuration file dialog
    FileDialog {
        id: exportDialog
        title: qsTr("Export EQ Configuration")
        nameFilters: [qsTr("EQ Configuration (*.json)"), qsTr("All Files (*.*)")]
        defaultSuffix: "json"
        onAccepted: {
            var path = selectedFile.toString();
            if (path.indexOf("file:///") === 0) {
                path = path.substring(8);
            } else if (path.indexOf("file://") === 0) {
                path = path.substring(7);
            }
            var ok = AudioEngine.exportEqToFile(path);
            if (ok) {
                showToast(I18n.t("eqExportSuccess"));
            } else {
                showToast(I18n.t("eqImportError"));
            }
        }
    }

    // Toast overlay
    Rectangle {
        visible: root.toastMessage.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        width: Math.min(root.width - 64, toastText.implicitWidth + 32)
        height: 40
        radius: 20
        color: Theme.surfaceContainerHighest
        border.width: 1
        border.color: Theme.borderSubtle
        z: 200

        Text {
            id: toastText
            anchors.centerIn: parent
            text: root.toastMessage
            font.pixelSize: 12
            font.bold: true
            color: Theme.textPrimary
        }
    }

    // Solid Window-level Background (100% Flat M3)
    Rectangle {
        anchors.fill: parent
        color: Theme.surface
    }

    // Top Title Bar Safety Mask (48px)
    Rectangle {
        id: titleBarMask
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 48
        color: Theme.surface
        z: 100
    }

    // ========================================================================
    // Standard Page Header: Title + Subtitle + Master Switch & Reset
    // ========================================================================
    Item {
        id: pageHeader
        anchors.top: titleBarMask.bottom
        anchors.topMargin: 16
        anchors.left: parent.left
        anchors.leftMargin: 32
        anchors.right: parent.right
        anchors.rightMargin: 32
        height: 52
        z: 90

        // Title Column
        ColumnLayout {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            RowLayout {
                spacing: 10

                SvgIcon {
                    width: 24
                    height: 24
                    source: "qrc:/assets/icons/sliders.svg"
                    color: Theme.primary
                }

                Text {
                    text: qsTr("Equalizer")
                    font.pixelSize: 28
                    font.bold: true
                    color: Theme.textPrimary
                }
            }

            Text {
                text: I18n.t("eqSubtitle")
                font.pixelSize: 13
                color: Theme.textMuted
            }
        }

        // Top Right: Import/Export + Reset Button + Master Switch
        RowLayout {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 12

            // Import Capsule Button
            Rectangle {
                height: 34
                radius: 17
                color: importMouse.containsMouse ? Theme.surfaceContainerHighest : Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitWidth: importRow.implicitWidth + 22

                Behavior on color { ColorAnimation { duration: 150 } }

                RowLayout {
                    id: importRow
                    anchors.centerIn: parent
                    spacing: 6

                    SvgIcon {
                        width: 13
                        height: 13
                        source: "qrc:/assets/icons/arrow_down.svg"
                        color: Theme.textPrimary
                    }

                    Text {
                        text: I18n.t("eqImport")
                        font.pixelSize: 12
                        font.bold: true
                        color: Theme.textPrimary
                    }
                }

                MouseArea {
                    id: importMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: importDialog.open()
                }
            }

            // Export Capsule Button
            Rectangle {
                height: 34
                radius: 17
                color: exportMouse.containsMouse ? Theme.surfaceContainerHighest : Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitWidth: exportRow.implicitWidth + 22

                Behavior on color { ColorAnimation { duration: 150 } }

                RowLayout {
                    id: exportRow
                    anchors.centerIn: parent
                    spacing: 6

                    SvgIcon {
                        width: 13
                        height: 13
                        source: "qrc:/assets/icons/arrow_up.svg"
                        color: Theme.textPrimary
                    }

                    Text {
                        text: I18n.t("eqExport")
                        font.pixelSize: 12
                        font.bold: true
                        color: Theme.textPrimary
                    }
                }

                MouseArea {
                    id: exportMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: exportDialog.open()
                }
            }

            // Reset Capsule Button
            Rectangle {
                height: 34
                radius: 17
                color: resetMouse.containsMouse ? Theme.surfaceContainerHighest : Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitWidth: resetRow.implicitWidth + 22

                Behavior on color { ColorAnimation { duration: 150 } }

                RowLayout {
                    id: resetRow
                    anchors.centerIn: parent
                    spacing: 6

                    SvgIcon {
                        width: 13
                        height: 13
                        source: "qrc:/assets/icons/refresh.svg"
                        color: Theme.textPrimary
                    }

                    Text {
                        text: qsTr("Reset")
                        font.pixelSize: 12
                        font.bold: true
                        color: Theme.textPrimary
                    }
                }

                MouseArea {
                    id: resetMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: AudioEngine.resetEq()
                }
            }

            // Master Switch & Label
            RowLayout {
                spacing: 10

                Text {
                    text: AudioEngine.eqEnabled ? qsTr("Enabled") : qsTr("Bypass")
                    font.pixelSize: 13
                    font.bold: true
                    color: AudioEngine.eqEnabled ? Theme.primary : Theme.textMuted
                }

                M3Switch {
                    id: masterSwitch
                    checked: AudioEngine.eqEnabled
                    onToggled: function(val) {
                        AudioEngine.setEqEnabled(val);
                    }
                }
            }
        }
    }

    // ========================================================================
    // Scrollable Equalizer Controls Area
    // ========================================================================
    Flickable {
        id: eqFlickable
        anchors.top: pageHeader.bottom
        anchors.topMargin: 20
        anchors.left: parent.left
        anchors.leftMargin: 32
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.bottom: parent.bottom
        contentWidth: width - 16
        contentHeight: eqContentCol.implicitHeight + 40
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: M3ScrollBar {
            anchors.right: parent.right
            anchors.rightMargin: 6
        }

        ColumnLayout {
            id: eqContentCol
            width: eqFlickable.contentWidth
            spacing: 20

            // ----------------------------------------------------------------
            // 0. Unplug Fallback State Indicator
            // ----------------------------------------------------------------
            Rectangle {
                visible: AudioEngine.deviceFallbackActive
                Layout.fillWidth: true
                radius: 16
                color: Theme.surfaceContainerHigh
                border.width: 1
                border.color: Theme.outlineVariant
                implicitHeight: 50

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 10

                    SvgIcon {
                        width: 18
                        height: 18
                        source: "qrc:/assets/icons/info.svg"
                        color: Theme.primary
                    }

                    Text {
                        text: I18n.t("eqDeviceFallback")
                        font.pixelSize: 12
                        font.bold: true
                        color: Theme.textPrimary
                        elide: Text.ElideRight
                    }
                }
            }

            // ----------------------------------------------------------------
            // 0.1 Output Device Selector Card
            // ----------------------------------------------------------------
            Rectangle {
                Layout.fillWidth: true
                radius: 20
                color: Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitHeight: deviceCol.implicitHeight + 36

                ColumnLayout {
                    id: deviceCol
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 12

                    Text {
                        text: I18n.t("eqDevice")
                        font.pixelSize: 11
                        font.bold: true
                        color: Theme.textMuted
                    }

                    M3ComboBox {
                        id: deviceCombo
                        Layout.fillWidth: true
                        model: root.deviceModel
                        currentValue: AudioEngine.selectedDevice
                        onValueChanged: function(val) {
                            AudioEngine.selectOutputDevice(val);
                        }
                    }
                }
            }

            // ----------------------------------------------------------------
            // 1. Sound Presets Card
            // ----------------------------------------------------------------
            Rectangle {
                Layout.fillWidth: true
                radius: 20
                color: Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitHeight: presetCol.implicitHeight + 36

                ColumnLayout {
                    id: presetCol
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 12

                    Text {
                        text: qsTr("Sound Presets")
                        font.pixelSize: 11
                        font.bold: true
                        color: Theme.textMuted
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: 10

                        Repeater {
                            model: root.presetNames

                            delegate: Rectangle {
                                id: presetChip
                                readonly property bool isActive: (AudioEngine.eqPreset === modelData)
                                height: 32
                                radius: 16
                                color: isActive ? Theme.primary : (chipMouse.containsMouse ? Theme.surfaceContainerHighest : Theme.surfaceContainer)
                                border.width: 1
                                border.color: isActive ? Theme.primary : Theme.borderSubtle
                                implicitWidth: chipText.implicitWidth + 24

                                Behavior on color { ColorAnimation { duration: 150 } }

                                Text {
                                    id: chipText
                                    anchors.centerIn: parent
                                    text: root.getPresetDisplayName(modelData)
                                    font.pixelSize: 12
                                    font.bold: presetChip.isActive
                                    color: presetChip.isActive ? Theme.onPrimary : Theme.textPrimary
                                }

                                MouseArea {
                                    id: chipMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        AudioEngine.applyEqPreset(modelData);
                                    }
                                }
                            }
                        }

                        // Custom Preset Indicator Chip
                        Rectangle {
                            visible: AudioEngine.eqPreset === "Custom"
                            height: 32
                            radius: 16
                            color: Theme.primary
                            implicitWidth: customChipText.implicitWidth + 24

                            Text {
                                id: customChipText
                                anchors.centerIn: parent
                                text: qsTr("Custom")
                                font.pixelSize: 12
                                font.bold: true
                                color: Theme.onPrimary
                            }
                        }
                    }
                }
            }

            // ----------------------------------------------------------------
            // 2. Preamp & 10-Band Sliders Card (Disabled & dimmed if bypass)
            // ----------------------------------------------------------------
            Rectangle {
                Layout.fillWidth: true
                radius: 20
                color: Theme.surfaceContainerLow
                border.width: 1
                border.color: Theme.borderSubtle
                implicitHeight: slidersMainCol.implicitHeight + 40
                opacity: AudioEngine.eqEnabled ? 1.0 : 0.5
                enabled: AudioEngine.eqEnabled

                Behavior on opacity { NumberAnimation { duration: 200 } }

                ColumnLayout {
                    id: slidersMainCol
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 24

                    // A. Preamp Horizontal Slider Box
                    Rectangle {
                        Layout.fillWidth: true
                        height: 68
                        radius: 16
                        color: Theme.surfaceContainer
                        border.width: 1
                        border.color: Theme.borderSubtle

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 16
                            anchors.rightMargin: 16
                            spacing: 16

                            // Preamp Icon + Info
                            RowLayout {
                                spacing: 12
                                Layout.preferredWidth: 320

                                Rectangle {
                                    width: 38
                                    height: 38
                                    radius: 12
                                    color: Theme.primary

                                    SvgIcon {
                                        anchors.centerIn: parent
                                        width: 18
                                        height: 18
                                        source: "qrc:/assets/icons/sliders.svg"
                                        color: Theme.onPrimary
                                    }
                                }

                                ColumnLayout {
                                    spacing: 2

                                    Text {
                                        text: qsTr("Preamp")
                                        font.pixelSize: 14
                                        font.bold: true
                                        color: Theme.textPrimary
                                    }

                                    Text {
                                        text: qsTr("Boost or attenuate master input to prevent clipping (Double-click to reset)")
                                        font.pixelSize: 11
                                        color: Theme.textMuted
                                        elide: Text.ElideRight
                                        Layout.maximumWidth: 260
                                    }
                                }
                            }

                            // Horizontal Slider Area
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                                spacing: 12

                                Text {
                                    text: "-12 dB"
                                    font.pixelSize: 11
                                    font.bold: true
                                    color: Theme.textMuted
                                }

                                // Interactive Preamp Slider Track
                                Item {
                                    id: preampSliderTrack
                                    Layout.fillWidth: true
                                    height: 28

                                    // Track Background
                                    Rectangle {
                                        anchors.centerIn: parent
                                        width: parent.width
                                        height: 6
                                        radius: 3
                                        color: Theme.surfaceContainerHighest

                                        // Center 0dB Notch
                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 2
                                            height: 12
                                            radius: 1
                                            color: Theme.outline
                                        }

                                        // Active Bidirectional Fill from Center
                                        Rectangle {
                                            readonly property real centerPos: parent.width * 0.5
                                            readonly property real currentRatio: (Math.max(-12.0, Math.min(12.0, AudioEngine.eqPreamp)) + 12.0) / 24.0
                                            readonly property real thumbPos: currentRatio * parent.width
                                            x: Math.min(centerPos, thumbPos)
                                            y: 0
                                            width: Math.abs(thumbPos - centerPos)
                                            height: parent.height
                                            radius: 3
                                            color: Theme.primary
                                        }
                                    }

                                    // Preamp Thumb Handle
                                    Rectangle {
                                        id: preampThumb
                                        readonly property real currentRatio: (Math.max(-12.0, Math.min(12.0, AudioEngine.eqPreamp)) + 12.0) / 24.0
                                        x: Math.max(0, Math.min(parent.width - width, currentRatio * parent.width - width * 0.5))
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 18
                                        height: 18
                                        radius: 9
                                        color: Theme.primary
                                        border.width: 2
                                        border.color: Theme.onPrimary
                                        scale: preampMouse.pressed ? 1.15 : (preampMouse.containsMouse ? 1.08 : 1.0)

                                        Behavior on scale { NumberAnimation { duration: 100 } }
                                    }

                                    MouseArea {
                                        id: preampMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor

                                        function updateValue(mouseX) {
                                            var ratio = Math.max(0.0, Math.min(1.0, mouseX / width));
                                            var val = (ratio * 24.0) - 12.0;
                                            val = Math.round(val * 10) / 10;
                                            AudioEngine.setEqPreamp(val);
                                        }

                                        onPositionChanged: function(mouse) {
                                            if (pressed) updateValue(mouse.x);
                                        }
                                        onPressed: function(mouse) {
                                            updateValue(mouse.x);
                                        }
                                        onDoubleClicked: {
                                            AudioEngine.setEqPreamp(0.0);
                                        }
                                    }
                                }

                                Text {
                                    text: "+12 dB"
                                    font.pixelSize: 11
                                    font.bold: true
                                    color: Theme.textMuted
                                }

                                // Preamp Value Badge (Double click to reset)
                                Rectangle {
                                    Layout.preferredWidth: 68
                                    Layout.preferredHeight: 30
                                    radius: 8
                                    color: Theme.surfaceContainerHighest
                                    border.width: 1
                                    border.color: Theme.borderSubtle

                                    Text {
                                        anchors.centerIn: parent
                                        text: root.formatDb(AudioEngine.eqPreamp)
                                        font.pixelSize: 11
                                        font.bold: true
                                        color: (Math.abs(AudioEngine.eqPreamp) > 0.05) ? Theme.primary : Theme.textPrimary
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onDoubleClicked: AudioEngine.setEqPreamp(0.0)
                                    }
                                }
                            }
                        }
                    }

                    // B. 10 Expandable Parametric Band Rows
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Repeater {
                            model: root.bandFrequencies

                            delegate: Rectangle {
                                id: bandCard
                                readonly property int bandIndex: index
                                readonly property real bandFreq: (AudioEngine.eqBandFreqs && AudioEngine.eqBandFreqs.length > index) ? AudioEngine.eqBandFreqs[index] : modelData.freq
                                readonly property real bandGain: (AudioEngine.eqBands && AudioEngine.eqBands.length > index) ? AudioEngine.eqBands[index] : 0.0
                                readonly property real bandQ: (AudioEngine.eqBandQs && AudioEngine.eqBandQs.length > index) ? AudioEngine.eqBandQs[index] : 1.414
                                readonly property bool bandBypass: (AudioEngine.eqBandBypass && AudioEngine.eqBandBypass.length > index) ? AudioEngine.eqBandBypass[index] : false

                                property bool expanded: false

                                Layout.fillWidth: true
                                Layout.preferredHeight: bandCard.expanded ? 232 : 132
                                radius: 16
                                color: Theme.surfaceContainer
                                border.width: 1
                                border.color: Theme.borderSubtle

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 14
                                    spacing: 10

                                    // Header Row
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 14

                                        // Vertical Gain Slider
                                        Item {
                                            id: gainSliderArea
                                            Layout.preferredWidth: 44
                                            Layout.preferredHeight: 92

                                            ColumnLayout {
                                                anchors.fill: parent
                                                spacing: 4

                                                // Gain Badge
                                                Rectangle {
                                                    Layout.fillWidth: true
                                                    height: 22
                                                    radius: 6
                                                    color: Theme.surfaceContainerHighest
                                                    border.width: 1
                                                    border.color: Theme.borderSubtle

                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: root.formatDb(bandCard.bandGain)
                                                        font.pixelSize: 9
                                                        font.bold: true
                                                        color: (Math.abs(bandCard.bandGain) > 0.05) ? Theme.primary : Theme.textPrimary
                                                    }

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onDoubleClicked: AudioEngine.setEqBand(bandCard.bandIndex, 0.0)
                                                    }
                                                }

                                                // Vertical Track
                                                Item {
                                                    id: vTrack
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true

                                                    Rectangle {
                                                        anchors.centerIn: parent
                                                        width: 6
                                                        height: parent.height - 10
                                                        radius: 3
                                                        color: Theme.surfaceContainerHighest

                                                        Rectangle {
                                                            anchors.centerIn: parent
                                                            width: 12
                                                            height: 2
                                                            radius: 1
                                                            color: Theme.outline
                                                        }

                                                        Rectangle {
                                                            readonly property real trackH: parent.height
                                                            readonly property real centerY: trackH * 0.5
                                                            readonly property real gainRatio: (12.0 - Math.max(-12.0, Math.min(12.0, bandCard.bandGain))) / 24.0
                                                            readonly property real targetY: gainRatio * trackH
                                                            x: 0
                                                            y: Math.min(centerY, targetY)
                                                            width: parent.width
                                                            height: Math.abs(targetY - centerY)
                                                            radius: 3
                                                            color: Theme.primary
                                                        }
                                                    }

                                                    Rectangle {
                                                        id: vThumb
                                                        readonly property real trackH: parent.height - 10
                                                        readonly property real gainRatio: (12.0 - Math.max(-12.0, Math.min(12.0, bandCard.bandGain))) / 24.0
                                                        y: 5 + Math.max(0, Math.min(trackH, gainRatio * trackH)) - (height * 0.5)
                                                        anchors.horizontalCenter: parent.horizontalCenter
                                                        width: 16
                                                        height: 16
                                                        radius: 8
                                                        color: Theme.primary
                                                        border.width: 2
                                                        border.color: Theme.onPrimary
                                                        scale: vMouse.pressed ? 1.15 : (vMouse.containsMouse ? 1.08 : 1.0)

                                                        Behavior on scale { NumberAnimation { duration: 100 } }
                                                    }

                                                    MouseArea {
                                                        id: vMouse
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        cursorShape: Qt.PointingHandCursor

                                                        function updateGain(mouseY) {
                                                            var trackH = height - 10;
                                                            var relY = Math.max(0.0, Math.min(trackH, mouseY - 5));
                                                            var ratio = relY / trackH;
                                                            var gain = 12.0 - (ratio * 24.0);
                                                            gain = Math.round(gain * 10) / 10;
                                                            AudioEngine.setEqBand(bandCard.bandIndex, gain);
                                                        }

                                                        onPositionChanged: function(mouse) {
                                                            if (pressed) updateGain(mouse.y);
                                                        }
                                                        onPressed: function(mouse) {
                                                            updateGain(mouse.y);
                                                        }
                                                        onDoubleClicked: {
                                                            AudioEngine.setEqBand(bandCard.bandIndex, 0.0);
                                                        }
                                                    }
                                                }
                                            }
                                        }

                                        // Band Info
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.alignment: Qt.AlignVCenter
                                            spacing: 4

                                            Text {
                                                text: I18n.t("eqBand") + " " + (bandCard.bandIndex + 1)
                                                font.pixelSize: 13
                                                font.bold: true
                                                color: Theme.textPrimary
                                            }

                                            Text {
                                                text: root.formatFreq(bandCard.bandFreq)
                                                font.pixelSize: 12
                                                font.bold: true
                                                color: Theme.primary
                                            }

                                            Text {
                                                text: root.formatDb(bandCard.bandGain)
                                                font.pixelSize: 11
                                                color: Theme.textMuted
                                            }
                                        }

                                        // Bypass Switch + Expand
                                        RowLayout {
                                            spacing: 12
                                            Layout.alignment: Qt.AlignVCenter

                                            RowLayout {
                                                spacing: 6
                                                Text {
                                                    text: I18n.t("eqBandBypass")
                                                    font.pixelSize: 11
                                                    color: bandCard.bandBypass ? Theme.primary : Theme.textMuted
                                                }
                                                M3Switch {
                                                    checked: bandCard.bandBypass
                                                    onToggled: function(val) {
                                                        AudioEngine.setEqBandBypass(bandCard.bandIndex, val);
                                                    }
                                                }
                                            }

                                            Rectangle {
                                                width: 28
                                                height: 28
                                                radius: 14
                                                color: expandMouse.containsMouse ? Theme.surfaceContainerHighest : Theme.surfaceContainer
                                                border.width: 1
                                                border.color: Theme.borderSubtle

                                                SvgIcon {
                                                    anchors.centerIn: parent
                                                    width: 16
                                                    height: 16
                                                    source: bandCard.expanded ? "qrc:/assets/icons/chevron_up.svg" : "qrc:/assets/icons/chevron_down.svg"
                                                    color: Theme.textMuted
                                                }

                                                MouseArea {
                                                    id: expandMouse
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: bandCard.expanded = !bandCard.expanded
                                                }
                                            }
                                        }
                                    }

                                    // Detail (visible when expanded)
                                    Rectangle {
                                        visible: bandCard.expanded
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 72
                                        radius: 12
                                        color: Theme.surfaceContainerLow
                                        border.width: 1
                                        border.color: Theme.borderSubtle

                                        ColumnLayout {
                                            anchors.fill: parent
                                            anchors.margins: 12
                                            spacing: 10

                                            // Frequency Slider
                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 10

                                                Text {
                                                    text: I18n.t("eqBandFrequency")
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                    color: Theme.textPrimary
                                                    Layout.preferredWidth: 64
                                                }

                                                Item {
                                                    id: freqSliderTrack
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true
                                                    height: 24

                                                    Rectangle {
                                                        anchors.centerIn: parent
                                                        width: parent.width
                                                        height: 4
                                                        radius: 2
                                                        color: Theme.surfaceContainerHighest

                                                        Rectangle {
                                                            readonly property real thumbX: root.freqToSlider(bandCard.bandFreq) * parent.width
                                                            x: 0
                                                            y: 0
                                                            width: thumbX
                                                            height: parent.height
                                                            radius: 2
                                                            color: Theme.primary
                                                        }
                                                    }

                                                    Rectangle {
                                                        x: Math.max(0, Math.min(parent.width - width, root.freqToSlider(bandCard.bandFreq) * parent.width - width * 0.5))
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        width: 14
                                                        height: 14
                                                        radius: 7
                                                        color: Theme.primary
                                                        border.width: 2
                                                        border.color: Theme.onPrimary
                                                    }

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        cursorShape: Qt.PointingHandCursor

                                                        function updateFreq(mouseX) {
                                                            var pos = Math.max(0.0, Math.min(1.0, mouseX / width));
                                                            var hz = Math.round(root.sliderToFreq(pos) / 10) * 10;
                                                            AudioEngine.setEqBandFrequency(bandCard.bandIndex, hz);
                                                        }

                                                        onPositionChanged: function(mouse) {
                                                            if (pressed) updateFreq(mouse.x);
                                                        }
                                                        onPressed: function(mouse) {
                                                            updateFreq(mouse.x);
                                                        }
                                                    }
                                                }

                                                Text {
                                                    text: root.formatFreq(bandCard.bandFreq)
                                                    font.pixelSize: 10
                                                    font.bold: true
                                                    color: Theme.textMuted
                                                    Layout.preferredWidth: 64
                                                }
                                            }

                                            // Q Slider
                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 10

                                                Text {
                                                    text: I18n.t("eqBandQ")
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                    color: Theme.textPrimary
                                                    Layout.preferredWidth: 64
                                                }

                                                Item {
                                                    id: qSliderTrack
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true
                                                    height: 24

                                                    Rectangle {
                                                        anchors.centerIn: parent
                                                        width: parent.width
                                                        height: 4
                                                        radius: 2
                                                        color: Theme.surfaceContainerHighest

                                                        Rectangle {
                                                            readonly property real thumbX: root.qToSlider(bandCard.bandQ) * parent.width
                                                            x: 0
                                                            y: 0
                                                            width: thumbX
                                                            height: parent.height
                                                            radius: 2
                                                            color: Theme.primary
                                                        }
                                                    }

                                                    Rectangle {
                                                        x: Math.max(0, Math.min(parent.width - width, root.qToSlider(bandCard.bandQ) * parent.width - width * 0.5))
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        width: 14
                                                        height: 14
                                                        radius: 7
                                                        color: Theme.primary
                                                        border.width: 2
                                                        border.color: Theme.onPrimary
                                                    }

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        cursorShape: Qt.PointingHandCursor

                                                        function updateQ(mouseX) {
                                                            var pos = Math.max(0.0, Math.min(1.0, mouseX / width));
                                                            var q = Math.round(root.sliderToQ(pos) * 100) / 100;
                                                            AudioEngine.setEqBandQ(bandCard.bandIndex, q);
                                                        }

                                                        onPositionChanged: function(mouse) {
                                                            if (pressed) updateQ(mouse.x);
                                                        }
                                                        onPressed: function(mouse) {
                                                            updateQ(mouse.x);
                                                        }
                                                    }
                                                }

                                                Text {
                                                    text: Number(bandCard.bandQ).toFixed(2)
                                                    font.pixelSize: 10
                                                    font.bold: true
                                                    color: Theme.textMuted
                                                    Layout.preferredWidth: 64
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
