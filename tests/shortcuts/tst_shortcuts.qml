import QtQuick
import QtQuick.Controls.Basic
import QtTest

TestCase {
    id: test
    name: "PlaybackShortcuts"
    when: windowShown
    width: 400
    height: 300

    property var subject

    function initTestCase() {
        var request = new XMLHttpRequest()
        request.open("GET", Qt.resolvedUrl("../../src/qml/Main.qml"), false)
        request.send()
        var source = request.responseText
        var start = source.indexOf("    function playbackShortcutsEnabled(")
        var end = source.indexOf("    Shortcut {\n        sequence: \"Escape\"", start)
        verify(start >= 0 && end > start, "Playback shortcut declarations not found")
        var declarations = source.substring(start, end).replace(/AudioEngine/g, "audioMock")
        var qml = 'import QtQuick; import QtQuick.Controls.Basic; import "../../src/qml/components" as Components; Item { id: window; ' +
            'readonly property var activeFocusItem: window.Window.window.activeFocusItem; ' +
            'property bool isNowPlayingOpen: false; ' +
            'property alias audio: audioMock; ' +
            'property alias field: field; property alias button: button; property alias slider: slider; property alias plain: plain; ' +
            'property int clicks: 0; ' +
            'QtObject { id: audioMock; property int playbackState: 0; property int durationMs: 30000; ' +
            'property int positionMs: 10000; property real volume: 0.5; ' +
            'function pause() { playbackState = 0 } function resume() { playbackState = 1 } ' +
            'function seek(value) { positionMs = value } } ' +
            'Item { id: plain; focus: true } TextInput { id: field; width: 120 } ' +
            'Slider { id: slider; from: 0; to: 100; value: 50; activeFocusOnTab: true } ' +
            'Components.M3Button { id: button; onClicked: window.clicks++ } ' + declarations + ' }'
        subject = Qt.createQmlObject(qml, test, "ShortcutSubject")
        verify(subject !== null)
    }

    function init() {
        subject.plain.forceActiveFocus()
        subject.audio.positionMs = 10000
        subject.audio.volume = 0.5
        subject.audio.playbackState = 0
        subject.isNowPlayingOpen = false
        subject.clicks = 0
        wait(20)
    }

    function test_playback() {
        keyClick(Qt.Key_Space); compare(subject.audio.playbackState, 1)
        keyClick(Qt.Key_Space); compare(subject.audio.playbackState, 0)
        keyClick(Qt.Key_Left); compare(subject.audio.positionMs, 5000)
        keyClick(Qt.Key_Right); compare(subject.audio.positionMs, 10000)
        keyClick(Qt.Key_Up); fuzzyCompare(subject.audio.volume, 0.55, 0.00001)
        keyClick(Qt.Key_Down); fuzzyCompare(subject.audio.volume, 0.5, 0.00001)
        keyClick(Qt.Key_Return); compare(subject.isNowPlayingOpen, true)
        keyClick(Qt.Key_Enter); compare(subject.isNowPlayingOpen, false)
    }

    function test_clamps() {
        subject.audio.positionMs = 2000
        keyClick(Qt.Key_Left); compare(subject.audio.positionMs, 0)
        subject.audio.positionMs = 28000
        keyClick(Qt.Key_Right); compare(subject.audio.positionMs, 30000)
        subject.audio.volume = 0.98
        keyClick(Qt.Key_Up); compare(subject.audio.volume, 1)
        subject.audio.volume = 0.02
        keyClick(Qt.Key_Down); compare(subject.audio.volume, 0)
    }

    function test_editableFocus() {
        subject.field.forceActiveFocus()
        verify(subject.field.activeFocus)
        subject.field.text = ""
        keyClick(Qt.Key_A)
        compare(subject.field.text, "a")
        subject.field.text = ""
        subject.field.cursorPosition = 0
        keyClick(Qt.Key_Space); keyClick(Qt.Key_Left); keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Up); keyClick(Qt.Key_Down); keyClick(Qt.Key_Return); keyClick(Qt.Key_Enter)
        compare(subject.audio.playbackState, 0)
        compare(subject.audio.positionMs, 10000)
        compare(subject.audio.volume, 0.5)
        compare(subject.isNowPlayingOpen, false)
    }

    function test_focusedControl() {
        subject.button.forceActiveFocus()
        verify(subject.button.activeFocus)
        keyClick(Qt.Key_Space); keyClick(Qt.Key_Return)
        compare(subject.clicks, 2)
        compare(subject.audio.playbackState, 0)
        compare(subject.isNowPlayingOpen, false)
    }

    function test_focusedSliderKeepsArrowBehavior() {
        subject.slider.value = 50
        subject.slider.forceActiveFocus()
        verify(subject.slider.activeFocus)
        keyClick(Qt.Key_Right)
        verify(subject.slider.value > 50)
        compare(subject.audio.positionMs, 10000)
        compare(subject.audio.volume, 0.5)
        keyClick(Qt.Key_Up)
        verify(subject.slider.value > 50)
        compare(subject.audio.volume, 0.5)
    }
}
