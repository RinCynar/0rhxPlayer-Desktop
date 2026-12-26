// Contained Material 3 Expressive morphing loading indicator.
// A filled circular container with a spring-physics morph polygon drawn
// inside it, following the contained style of the M3e loading indicator
// reference sample.
import QtQuick
import rhx.theme 1.0

Item {
    id: loaderRoot

    width: size
    height: size
    implicitWidth: size
    implicitHeight: size

    property int size: 38
    property color color: Theme.primary
    property bool running: true

    // Container fill drawn behind the morph shape
    property color containerColor: Theme.surfaceContainer

    // Timing and motion constants (seconds, radians per second)
    readonly property real stepDuration: 0.65
    readonly property real baseSpinSpeed: 1.25
    readonly property real kickPerStep: Math.PI / 2

    // Spring parameters: morph interpolation and the 90-degree rotation kick
    readonly property real morphStiffness: 200.0
    readonly property real morphDampingRatio: 0.6
    readonly property real kickStiffness: 180.0
    readonly property real kickDampingRatio: 0.65

    readonly property real twoPi: Math.PI * 2

    // Accumulated active animation time in seconds; frozen while not running
    property real elapsed: 0.0
    property real lastTickTime: 0.0

    // Six polar shapes, each sampled as a flat [x, y, ...] point array
    property var shapes: []

    onColorChanged: if (canvas) canvas.requestPaint()
    onContainerColorChanged: if (canvas) canvas.requestPaint()

    onRunningChanged: {
        // Stale tick timestamps must not advance elapsed time after a pause
        if (!running) lastTickTime = 0.0
    }

    Component.onCompleted: {
        initShapes()
        recalculate()
    }

    Timer {
        id: tickTimer
        interval: 16
        repeat: true
        triggeredOnStart: true
        running: loaderRoot.running
        onTriggered: {
            var now = Date.now() / 1000.0
            if (loaderRoot.lastTickTime > 0.0) {
                var delta = now - loaderRoot.lastTickTime
                // Clamp guards against a jump after a stall or system sleep
                if (delta > 0.0 && delta < 0.25)
                    loaderRoot.elapsed += delta
            }
            loaderRoot.lastTickTime = now
            loaderRoot.recalculate()
        }
    }

    // Underdamped spring step response: 0 -> 1 with overshoot and settle-back
    function springStep(x, stiffness, dampingRatio) {
        if (x <= 0) return 0
        var w0 = Math.sqrt(stiffness)
        var zeta = dampingRatio
        if (zeta < 1) {
            var wd = w0 * Math.sqrt(1 - zeta * zeta)
            var envelope = Math.exp(-zeta * w0 * x)
            return 1 - envelope * (Math.cos(wd * x)
                                   + (zeta / Math.sqrt(1 - zeta * zeta)) * Math.sin(wd * x))
        }
        var critically = Math.exp(-w0 * x)
        return 1 - critically * (1 + w0 * x)
    }

    // Lobe profile: ripple with the given lobe count and amplitude
    function lobeFn(lobes, amp) {
        return function(theta) {
            return 0.92 + amp * Math.cos(lobes * theta)
        }
    }

    // Regular polygon radius profile with rounded corners; the sharp-corner
    // base radius is clamped to 1.38 as in the reference
    function roundedPolygonFn(sides, roundness) {
        return function(theta) {
            var sector = Math.PI * 2 / sides
            var local = ((theta % sector) + sector) % sector - sector / 2
            var base = Math.cos(sector / 2) / Math.cos(local)
            return (1 - roundness) + Math.min(base, 1.38) * roundness
        }
    }

    // Sample a polar radius function into a flat [x, y, ...] point array
    function samplePolarShape(fn, segments) {
        var pts = []
        for (var i = 0; i < segments; i++) {
            var theta = (i / segments) * loaderRoot.twoPi
            var r = fn(theta)
            pts.push(Math.cos(theta) * r, Math.sin(theta) * r)
        }
        return pts
    }

    function initShapes() {
        var n = 160
        shapes = [
            samplePolarShape(function(theta) { return 1.0 }, n),
            samplePolarShape(lobeFn(8, 0.14), n),
            samplePolarShape(roundedPolygonFn(4, 0.36), n),
            samplePolarShape(lobeFn(5, 0.22), n),
            samplePolarShape(roundedPolygonFn(6, 0.32), n),
            samplePolarShape(lobeFn(12, 0.11), n)
        ]
    }

    // Linear interpolation between two point arrays; t may exceed 1.0
    function lerpShapes(a, b, t) {
        var out = []
        for (var i = 0; i < a.length; i += 2)
            out.push(a[i] + (b[i] - a[i]) * t,
                     a[i + 1] + (b[i + 1] - a[i + 1]) * t)
        return out
    }

    function recalculate() {
        if (shapes.length === 0) return
        var totalSteps = shapes.length
        var stepFloat = elapsed / stepDuration
        var stepIndex = Math.floor(stepFloat)
        var stepTime = elapsed - stepIndex * stepDuration

        var idxA = stepIndex % totalSteps
        var idxB = (stepIndex + 1) % totalSteps

        var t = springStep(stepTime, morphStiffness, morphDampingRatio)
        canvas.points = lerpShapes(shapes[idxA], shapes[idxB], t)

        // Continuous base spin plus a 90-degree spring kick per shape change
        var rotSpring = springStep(stepTime, kickStiffness, kickDampingRatio)
        canvas.rotationAngle = elapsed * baseSpinSpeed + (stepIndex + rotSpring) * kickPerStep
        canvas.requestPaint()
    }

    // Fill a polygon from flat points with per-point rotation and radius scaling
    function drawPolygon(ctx, pts, cx, cy, radius, rotation) {
        var cosR = Math.cos(rotation)
        var sinR = Math.sin(rotation)
        ctx.beginPath()
        for (var i = 0; i < pts.length; i += 2) {
            var rx = pts[i] * cosR - pts[i + 1] * sinR
            var ry = pts[i] * sinR + pts[i + 1] * cosR
            var x = cx + rx * radius
            var y = cy + ry * radius
            if (i === 0) ctx.moveTo(x, y)
            else ctx.lineTo(x, y)
        }
        ctx.closePath()
        ctx.fill()
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        smooth: true
        renderTarget: Canvas.Image

        property var points: []
        property real rotationAngle: 0.0

        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        onPaint: {
            var ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)

            var cx = width / 2.0
            var cy = height / 2.0
            var m = Math.min(width, height)

            // Contained style: container circle under the morph polygon
            ctx.fillStyle = loaderRoot.containerColor
            ctx.beginPath()
            ctx.arc(cx, cy, m * 0.45, 0, loaderRoot.twoPi)
            ctx.fill()

            ctx.fillStyle = loaderRoot.color
            loaderRoot.drawPolygon(ctx, points, cx, cy, m * 0.26, rotationAngle)
        }
    }
}
