import QtQuick
import rhx.theme 1.0
import rhx.ui 1.0

// M3 cookie image container.
// Renders the source image (or a fallback fill and icon) clipped to a
// restrained 12-sided cookie silhouette: a soft squircle with a faint
// 12-petal scallop. While a source image loads, the silhouette morphs to
// the adjacent Material 3 scalloped shape and settles back once loading
// finishes. The morph is spring-driven and runs only while a load is in
// progress; at rest the container is static.
Item {
    id: cookieRoot

    property url source: ""
    property color fallbackColor: Theme.surfaceContainerHigh
    property url fallbackIcon: ""
    property color fallbackIconColor: Theme.primary
    property int fallbackIconSize: 24

    // Restrained 12-sided cookie: soft squircle with a faint 12-petal scallop.
    readonly property real cookieB0: 0.87
    readonly property real cookieB4: -0.05
    readonly property real cookieB8: 0.0
    readonly property real cookieB12: 0.05

    // Adjacent Material 3 shape (scalloped medallion) for the loading morph.
    readonly property real scallopB0: 0.89
    readonly property real scallopB4: 0.0
    readonly property real scallopB8: 0.0
    readonly property real scallopB12: 0.10

    // 0 = base cookie, 1 = adjacent scalloped shape.
    property real morphT: 0.0

    // Records the highest morphT reached, for verification purposes.
    readonly property real maxMorphT: morphTMax
    property real morphTMax: 0.0

    readonly property bool loading: cookieRoot.source !== ""
            && img.status !== Image.Ready && img.status !== Image.Error

    // Spring-driven morph: the Behavior animates morphT with spring physics
    // whenever it changes. Only image loading changes it, so the morph runs
    // only during a load transition.
    Behavior on morphT {
        SpringAnimation {
            spring: 100.0
            damping: 20.0
            mass: 1.0
        }
    }

    onMorphTChanged: {
        if (cookieRoot.morphT > cookieRoot.morphTMax)
            cookieRoot.morphTMax = cookieRoot.morphT
        updateShape()
    }

    // Trigger the morph from loading state changes. The Behavior on morphT
    // handles the spring animation automatically.
    onLoadingChanged: {
        cookieRoot.morphT = cookieRoot.loading ? 1.0 : 0.0
    }

    function updateShape() {
        var t = cookieRoot.morphT
        // Clamp to [0, 1] so spring overshoot does not distort the silhouette.
        if (t < 0.0) t = 0.0
        else if (t > 1.0) t = 1.0
        canvas.b0 = cookieRoot.cookieB0 + (cookieRoot.scallopB0 - cookieRoot.cookieB0) * t
        canvas.b4 = cookieRoot.cookieB4 + (cookieRoot.scallopB4 - cookieRoot.cookieB4) * t
        canvas.b8 = cookieRoot.cookieB8 + (cookieRoot.scallopB8 - cookieRoot.cookieB8) * t
        canvas.b12 = cookieRoot.cookieB12 + (cookieRoot.scallopB12 - cookieRoot.cookieB12) * t
        canvas.requestPaint()
    }

    // Loads the source; rendered through the canvas so it stays clipped to
    // the cookie silhouette. Kept transparent to avoid a second unclipped render.
    Image {
        id: img
        anchors.fill: parent
        source: cookieRoot.source
        fillMode: Image.PreserveAspectCrop
        smooth: true
        antialiasing: true
        opacity: 0.0

        onStatusChanged: {
            canvas.requestPaint()
            if (status === Image.Loading) {
                cookieRoot.morphT = 1.0
            } else if (status === Image.Ready || status === Image.Error) {
                cookieRoot.morphT = 0.0
            }
        }
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        smooth: true

        property real b0: cookieRoot.cookieB0
        property real b4: cookieRoot.cookieB4
        property real b8: cookieRoot.cookieB8
        property real b12: cookieRoot.cookieB12
        property bool painted: false

        onB0Changed: requestPaint()
        onB4Changed: requestPaint()
        onB8Changed: requestPaint()
        onB12Changed: requestPaint()

        Component.onCompleted: requestPaint()

        onPaint: {
            painted = true
            var ctx = getContext("2d");
            ctx.clearRect(0, 0, width, height);

            // Opaque base so the container never shows through the silhouette.
            ctx.fillStyle = cookieRoot.fallbackColor;
            ctx.fillRect(0, 0, width, height);

            var cx = width / 2.0;
            var cy = height / 2.0;
            var R = Math.min(cx, cy) - 1.0;

            ctx.beginPath();
            var steps = 144;
            for (var i = 0; i <= steps; ++i) {
                var theta = (i / steps) * 2.0 * Math.PI;
                var r = R * (b0 + b4 * Math.cos(4.0 * theta)
                             + b8 * Math.cos(8.0 * theta)
                             + b12 * Math.cos(12.0 * theta));
                var x = cx + r * Math.cos(theta);
                var y = cy + r * Math.sin(theta);
                if (i === 0) ctx.moveTo(x, y);
                else ctx.lineTo(x, y);
            }
            ctx.closePath();
            ctx.clip();

            if (img.status === Image.Ready) {
                // Center-crop (PreserveAspectCrop) the source into the cookie.
                var iw = img.implicitWidth;
                var ih = img.implicitHeight;
                if (iw > 0 && ih > 0) {
                    var scale = Math.max(width / iw, height / ih);
                    var sw = width / scale;
                    var sh = height / scale;
                    var sx = (iw - sw) / 2.0;
                    var sy = (ih - sh) / 2.0;
                    ctx.drawImage(img, sx, sy, sw, sh, 0, 0, width, height);
                } else {
                    ctx.drawImage(img, 0, 0, width, height);
                }
            }
        }
    }

    SvgIcon {
        id: fallbackIconItem
        anchors.centerIn: parent
        width: cookieRoot.fallbackIconSize
        height: cookieRoot.fallbackIconSize
        source: cookieRoot.fallbackIcon
        color: cookieRoot.fallbackIconColor
        visible: cookieRoot.fallbackIcon !== "" && img.status !== Image.Ready
    }
}
