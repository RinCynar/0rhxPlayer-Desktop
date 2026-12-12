import QtQuick
import QtTest

// P63-T1: verifies the per-word romaji alignment mechanism used by the
// NowPlayingView lyrics delegate. The delegate renders a Flow of segment-pair
// columns; each column holds the romaji Text above the matching Japanese
// source Text. This test instantiates the same layout with a mock segment
// list and checks, for every segment, that the romaji sits above its source
// and is horizontally aligned with it.
TestCase {
    id: test
    name: "RomajiAlign"
    when: windowShown
    width: 800
    height: 400

    // Mock of the model.romajiSegments list (source/romaji pairs in order).
    property var segments: [
        { source: "[\u82b1\u8b5c]:", romaji: "" },
        { source: "\u4eca", romaji: "ima" },
        { source: "\u307e\u3067", romaji: "made" },
        { source: "\u7de0\u3063\u3066", romaji: "shiba tte" }
    ]

    // Replicates the delegate's aligned layout: a Flow of Columns, each with
    // the romaji Text above the source Text.
    Item {
        id: layout
        width: test.width
        height: 200

        Flow {
            id: segFlow
            width: layout.width
            spacing: 8

            Repeater {
                id: segRepeater
                model: test.segments
                delegate: Column {
                    id: cell
                    objectName: "romajiSegmentCell"
                    spacing: 0

                    Text {
                        id: romajiText
                        objectName: "romajiSegmentText"
                        width: parent.width
                        text: modelData.romaji
                        visible: text.length > 0
                        font.pixelSize: 15
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        id: sourceText
                        objectName: "romajiSegmentSourceText"
                        width: parent.width
                        text: modelData.source
                        font.pixelSize: 30
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }
        }
    }

    function test_alignmentPerSegment() {
        // Every romaji Text must sit above its matching source Text within
        // the same cell, and the cell's horizontal center must be shared.
        verify(segRepeater.count === test.segments.length, "One cell per segment");
        for (var i = 0; i < segRepeater.count; ++i) {
            var cell = segRepeater.itemAt(i);
            var romajiItem = cell.children[0];
            var sourceItem = cell.children[1];
            verify(romajiItem.objectName === "romajiSegmentText", "romaji first in cell");
            verify(sourceItem.objectName === "romajiSegmentSourceText", "source second in cell");
            // When the romaji is visible it must sit above its source text.
            if (romajiItem.visible) {
                verify(romajiItem.y + romajiItem.height <= sourceItem.y + 1,
                    "romaji above source in cell " + i);
                // Both texts share the cell width; their horizontal centers align.
                var romajiCenter = romajiItem.x + romajiItem.width / 2;
                var sourceCenter = sourceItem.x + sourceItem.width / 2;
                fuzzyCompare(romajiCenter, sourceCenter, 0.5,
                    "horizontal centers align in cell " + i);
            }
            // Text content matches the model pair.
            compare(sourceItem.text, test.segments[i].source, "source text matches model");
            if (test.segments[i].romaji.length > 0)
                compare(romajiItem.text, test.segments[i].romaji, "romaji text matches model");
        }
    }

    function test_emptyRomajiCellStillAligns() {
        // The tag segment has empty romaji: the source still renders and the
        // cell keeps its position (romaji contributes no width).
        var firstCell = segRepeater.itemAt(0);
        var sourceItem = firstCell.children[1];
        compare(sourceItem.text, test.segments[0].source);
        verify(sourceItem.height > 0, "tag source text renders");
        var romajiItem = firstCell.children[0];
        verify(!romajiItem.visible, "empty romaji hidden");
    }
}
