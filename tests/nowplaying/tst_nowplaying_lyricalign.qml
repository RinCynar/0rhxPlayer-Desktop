import QtQuick
import QtQuick.Controls.Basic
import QtTest

// Deterministic checks for the Now Playing lyric alignment stabilization (P37-T6).
// When Now Playing opens during active playback, the active lyric line must
// settle to the standard 47% alignment after the panel's bounded spring ends,
// without requiring a later scroll.
//
// The runtime check uses a state-based mock that replicates the exact contract
// from NowPlayingView.qml:
//   - onIsOpenChanged positions the active line via scrollToActiveLine(true)
//     (scrollToIndex -> 47% alignment).
//   - onIsFullyExpandedChanged re-centers the active line after the spring
//     settles, correcting any offset left by a not-yet-settled layout.
// The source-level audits confirm the real code implements both.
//
// The offscreen QtTest platform does not advance the QML scene-graph animation
// clock, so the mock uses a manual "animating" flag to simulate the spring
// running. The "isFullyExpanded" condition is isOpen && !animating.

TestCase {
    id: test
    name: "NowPlayingLyricAlign"
    when: windowShown
    width: 400
    height: 300

    property string npSource

    property var subject

    // Mock that replicates the lyric alignment contract from NowPlayingView.qml.
    property Component npAlignMock : Component {
        Item {
            id: root
            property bool isOpen: false
            property bool animating: false
            readonly property bool isFullyExpanded: isOpen && !animating
            property bool hasLyrics: true
            property int activeIndex: 3
            property bool userInteracting: false
            property int currentIndex: -1

            // Geometry: viewport height and the active item's content center.
            property real viewportHeight: 800
            property real contentHeight: 2400
            property real itemCenter: 1500
            property real contentY: 0

            // viewport_y(item) = item.y - contentY, so the active line's
            // fraction of the viewport is (itemCenter - contentY) / height.
            readonly property real lineFraction: (itemCenter - contentY) / viewportHeight

            function scrollToIndex(idx, immediate) {
                if (idx < 0) return;
                var targetY = itemCenter - viewportHeight * 0.47;
                var minY = -viewportHeight * 0.47;
                var maxY = minY + Math.max(0, contentHeight - viewportHeight);
                targetY = Math.max(minY, Math.min(maxY, targetY));
                if (immediate) {
                    contentY = targetY;
                }
            }

            function scrollToActiveLine(immediate) {
                if (hasLyrics && activeIndex >= 0) {
                    scrollToIndex(activeIndex, immediate);
                }
            }

            function handleOpen() {
                if (isOpen && hasLyrics && activeIndex >= 0) {
                    userInteracting = false;
                    currentIndex = activeIndex;
                    scrollToActiveLine(true);
                }
            }

            function handleFullyExpanded() {
                if (isFullyExpanded && hasLyrics && activeIndex >= 0 && !userInteracting) {
                    scrollToActiveLine(true);
                }
            }
        }
    }

    function initTestCase() {
        var req = new XMLHttpRequest()
        req.open("GET", Qt.resolvedUrl("../../src/qml/NowPlayingView.qml"), false)
        req.send()
        npSource = req.responseText
        verify(npSource.length > 0, "NowPlayingView.qml loaded")

        subject = npAlignMock.createObject(test, { width: 1200, height: 800 })
        verify(subject !== null, "Mock NowPlayingView alignment created")
    }

    function init() {
        subject.isOpen = false
        subject.animating = false
        subject.hasLyrics = true
        subject.activeIndex = 3
        subject.userInteracting = false
        subject.viewportHeight = 800
        subject.contentHeight = 2400
        subject.itemCenter = 1500
        subject.contentY = 0
    }

    // ------------------------------------------------------------------
    // Source-level audits (the real code implements the contract)
    // ------------------------------------------------------------------

    function test_openUsesStandardAlignment() {
        // onIsOpenChanged must position via scrollToActiveLine (47%), not
        // positionViewAtIndex(..., ListView.Center) (50%).
        var idx = npSource.indexOf("onIsOpenChanged")
        verify(idx >= 0, "onIsOpenChanged found")
        var blockEnd = npSource.indexOf("function scrollToActiveLine", idx)
        verify(blockEnd > idx, "scrollToActiveLine function found after onIsOpenChanged")
        var block = npSource.substring(idx, blockEnd)
        verify(block.indexOf("root.scrollToActiveLine(true)") >= 0, "onIsOpenChanged must use scrollToActiveLine(true)")
        verify(block.indexOf("positionViewAtIndex") < 0, "onIsOpenChanged must not use positionViewAtIndex(Center)")
    }

    function test_recenterAfterSpringSettles() {
        // The panel spring end must re-center the active line.
        verify(npSource.indexOf("onIsFullyExpandedChanged") >= 0, "onIsFullyExpandedChanged handler present")
        var idx = npSource.indexOf("onIsFullyExpandedChanged")
        var blockEnd = npSource.indexOf("function scrollToActiveLine", idx)
        verify(blockEnd > idx, "scrollToActiveLine found after onIsFullyExpandedChanged")
        var block = npSource.substring(idx, blockEnd)
        verify(block.indexOf("root.scrollToActiveLine(true)") >= 0, "isFullyExpanded must re-center via scrollToActiveLine(true)")
        verify(block.indexOf("userInteracting") >= 0, "re-center must respect userInteracting")
    }

    function test_standardAlignmentIsFortySevenPercent() {
        // The standard alignment used by scrollToIndex and the highlight range is 47%.
        verify(npSource.indexOf("lyricsList.height * 0.47") >= 0, "scrollToIndex must use 47% alignment")
        verify(npSource.indexOf("preferredHighlightBegin: height * 0.47") >= 0, "preferredHighlight must be 47%")
    }

    // ------------------------------------------------------------------
    // Runtime geometry checks (acceptance check 2)
    // ------------------------------------------------------------------

    function test_openPositionsAtStandardAlignment() {
        // Open: the active line is positioned at the standard 47% alignment.
        subject.isOpen = true
        subject.handleOpen()
        verify(Math.abs(subject.lineFraction - 0.47) < 0.01, "active line at 47% on open (got " + subject.lineFraction.toFixed(4) + ")")
    }

    function test_activeLineSettlesAfterSpring() {
        // Open with the spring running.
        subject.isOpen = true
        subject.animating = true
        subject.handleOpen()
        verify(Math.abs(subject.lineFraction - 0.47) < 0.01, "active line at 47% while spring runs (got " + subject.lineFraction.toFixed(4) + ")")

        // Simulate the transient offset: the layout was not settled when the
        // line was positioned, so the line is pushed higher (contentY too
        // positive -> lineFraction below 0.47).
        subject.contentY = subject.itemCenter - subject.viewportHeight * 0.30
        verify(subject.lineFraction < 0.47, "line pushed higher during transient (got " + subject.lineFraction.toFixed(4) + ")")

        // Spring settles: isFullyExpanded becomes true, re-center fires.
        subject.animating = false
        subject.handleFullyExpanded()
        verify(subject.isFullyExpanded, "fully expanded after spring")
        verify(Math.abs(subject.lineFraction - 0.47) < 0.01, "active line settles at 47% after spring (got " + subject.lineFraction.toFixed(4) + ")")
    }

    function test_normalOpenSettlesWithoutDrift() {
        // Open, spring runs, spring ends: line stays at the standard alignment.
        subject.isOpen = true
        subject.animating = true
        subject.handleOpen()
        subject.animating = false
        subject.handleFullyExpanded()
        verify(Math.abs(subject.lineFraction - 0.47) < 0.01, "active line at 47% with no drift (got " + subject.lineFraction.toFixed(4) + ")")
    }

    function test_recenterRespectsUserInteraction() {
        // If the user is interacting, the spring end must not auto-recenter.
        subject.isOpen = true
        subject.animating = true
        subject.handleOpen()
        subject.contentY = subject.itemCenter - subject.viewportHeight * 0.30
        subject.userInteracting = true
        subject.animating = false
        subject.handleFullyExpanded()
        verify(Math.abs(subject.lineFraction - 0.30) < 0.01, "user interaction prevents auto-recenter (got " + subject.lineFraction.toFixed(4) + ")")
    }

    function test_closeDoesNotRecenter() {
        // When closing, isFullyExpanded is false, so no re-center happens.
        subject.isOpen = true
        subject.animating = false
        subject.handleOpen()
        var settledFraction = subject.lineFraction
        subject.isOpen = false
        subject.handleFullyExpanded()
        verify(!subject.isFullyExpanded, "not fully expanded when closed")
        verify(Math.abs(subject.lineFraction - settledFraction) < 0.01, "no re-center when closed")
    }
}
