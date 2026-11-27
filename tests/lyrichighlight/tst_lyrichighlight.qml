import QtQuick
import QtQuick.Controls.Basic
import QtTest

TestCase {
    id: test
    name: "LyricHighlight"
    when: windowShown
    width: 400
    height: 300

    property var subject

    function initTestCase() {
        // Extract the word-highlight functions from NowPlayingView.qml and run
        // them in a mock context (same pattern as tests/shortcuts/tst_shortcuts.qml).
        var request = new XMLHttpRequest()
        request.open("GET", Qt.resolvedUrl("../../src/qml/NowPlayingView.qml"), false)
        request.send()
        var source = request.responseText
        var start = source.indexOf("    function interpolateHexColor(")
        var be = source.indexOf("    function buildEnhancedLyricHtml(")
        var end = source.indexOf("    function ", be + 10)
        verify(start >= 0 && be > start && end > be, "Lyric highlight functions not found in NowPlayingView.qml")
        var declarations = source.substring(start, end)
        var qml = 'import QtQuick; import rhx.theme 1.0; Item { id: root; ' + declarations + ' }'
        subject = Qt.createQmlObject(qml, test, "LyricSubject")
        verify(subject !== null)
    }

    function test_completedWord() {
        var words = [{text: "Hello", startMs: 0, endMs: 1000}];
        var html = subject.buildEnhancedLyricHtml(words, 1100);
        var expected = "<font color='#ffffff'>Hello</font>";
        compare(html.toLowerCase(), expected.toLowerCase(), "Completed word should use textPrimary");
    }

    function test_activeWordInterpolation() {
        var words = [{text: "Hello", startMs: 0, endMs: 1000}];

        // Start of word: prog = 0.0 -> should be textMuted
        var htmlStart = subject.buildEnhancedLyricHtml(words, 0);
        compare(htmlStart.toLowerCase(), "<font color='#8e918f'>hello</font>", "Active word start should be textMuted");

        // End of word: prog = 1.0 -> should be textPrimary
        var htmlEnd = subject.buildEnhancedLyricHtml(words, 1000);
        compare(htmlEnd.toLowerCase(), "<font color='#ffffff'>hello</font>", "Active word end should be textPrimary");
    }

    function test_inactiveWord() {
        var words = [{text: "Hello", startMs: 1000, endMs: 2000}];
        var html = subject.buildEnhancedLyricHtml(words, 500);
        compare(html.toLowerCase(), "<font color='#8e918f'>hello</font>", "Inactive word should use textMuted");
    }

    function test_lineLevelHighlight() {
        // Source audit: the word-highlight formatter must use textPrimary/textMuted
        // only as specified, and the timing/interpolation math must stay untouched.
        var request = new XMLHttpRequest()
        request.open("GET", Qt.resolvedUrl("../../src/qml/NowPlayingView.qml"), false)
        request.send()
        var source = request.responseText
        verify(source.indexOf('"" + Qt.color(Theme.textPrimary)') >= 0, "activeCol must use Theme.textPrimary")
        verify(source.indexOf('"" + Qt.color(Theme.textMuted)') >= 0, "inactiveCol must use Theme.textMuted")
        verify(source.indexOf("root.interpolateHexColor(inactiveCol, activeCol, prog)") >= 0, "midCol must interpolate inactive->active")
        verify(source.indexOf("if (currentPos >= eMs)") >= 0, "completed-word branch must remain")
        verify(source.indexOf("(currentPos - sMs) / span") >= 0, "timing interpolation math must remain")
    }
}
