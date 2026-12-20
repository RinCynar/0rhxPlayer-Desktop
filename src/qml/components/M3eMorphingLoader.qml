import QtQuick
import rhx.theme 1.0

// Material 3 Expressive morphing loading indicator (contained style).
// Port of the reference sample: filled circular background container,
// spring-physics morph between 7 polar shapes, continuous spin with a
// 90-degree spring kick on every shape change.
Item {
    id: loaderRoot

    readonly property real TAU: Math.PI * 2

    width: size
    height: size
    implicitWidth: size
    implicitHeight: size

    property int size: 38
    property color color: Theme.primary
    property bool running: true

    // Container fill behind the morphing shape (reference: contained mode)
    property color containerColor: Theme.primaryContainer

    // Reference: stepDuration = 0.65 s per shape, baseSpinSpeed = 1.25 rad/s,
    // rotPerStep = 90 degrees of spring kick per shape change
    readonly property real stepDuration: 0.65
    readonly property real baseSpinSpeed: 1.25
    readonly property real rotPerStep: Math.PI / 2

    // Seconds of active animation; accumulates only while running
    property real elapsed: 0.0

    // Pre-sampled shape outlines (flat [x, y, ...] arrays)
    property var shapes: []

    onColorChanged: {
        if (canvas) canvas.requestPaint();
    }

    Component.onCompleted: {
        initShapes();
        canvas.requestPaint();
    }

    Timer {
        id: tickTimer
        interval: 16
        repeat: true
        running: loaderRoot.running && loaderRoot.visible
        onTriggered: {
            loaderRoot.elapsed += interval / 1000.0;
            canvas.requestPaint();
        }
    }

    // --- Spring physics (reference springStep, underdamped step response) ---

    function springStep(x, stiffness, dampingRatio) {
        if (x <= 0) return 0;
        var w0 = Math.sqrt(stiffness);
        var zeta = dampingRatio;
        if (zeta < 1) {
            var wd = w0 * Math.sqrt(1 - zeta * zeta);
            var envelope = Math.exp(-zeta * w0 * x);
            return 1 - envelope * (Math.cos(wd * x) + (zeta / Math.sqrt(1 - zeta * zeta)) * Math.sin(wd * x));
        } else {
            var envelopeCrit = Math.exp(-w0 * x);
            return 1 - envelopeCrit * (1 + w0 * x);
        }
    }

    // --- Polar shape functions (reference lobeFn / roundedPolygonFn / circle) ---

    function circleFn() {
        return function(theta) { return 1.0; };
    }

    function lobeFn(lobes, amp) {
        return function(theta) {
            return 0.92 + amp * Math.cos(lobes * theta);
        };
    }

    function roundedPolygonFn(sides, roundness) {
        return function(theta) {
            var sector = loaderRoot.TAU / sides;
            var local = ((theta % sector) + sector) % sector - sector / 2;
            var base = Math.cos(sector / 2) / Math.cos(local);
            return (1 - roundness) + Math.min(base, 1.38) * roundness;
        };
    }

    // Reference samplePolarShape: uniform theta sampling over one full turn
    function samplePolarShape(fn, segments) {
        var pts = [];
        for (var i = 0; i < segments; i++) {
            var theta = (i / segments) * loaderRoot.TAU;
            var r = fn(theta);
            pts.push(Math.cos(theta) * r, Math.sin(theta) * r);
        }
        return pts;
    }

    function initShapes() {
        var N = 160;
        loaderRoot.shapes = [
            samplePolarShape(circleFn(), N),
            samplePolarShape(lobeFn(8, 0.14), N),
            samplePolarShape(roundedPolygonFn(4, 0.36), N),
            samplePolarShape(lobeFn(5, 0.22), N),
            samplePolarShape(roundedPolygonFn(6, 0.32), N),
            samplePolarShape(lobeFn(12, 0.11), N),
            samplePolarShape(circleFn(), N)
        ];
    }

    // Reference lerpShapes (flat arrays)
    function lerpShapes(a, b, t) {
        var out = new Array(a.length);
        for (var i = 0; i < a.length; i += 2) {
            out[i] = a[i] + (b[i] - a[i]) * t;
            out[i + 1] = a[i + 1] + (b[i + 1] - a[i + 1]) * t;
        }
        return out;
    }

    // Reference drawPolygon: rotate and scale each vertex, then fill
    function drawPolygon(ctx, pts, cx, cy, radius, rotation) {
        var cosR = Math.cos(rotation);
        var sinR = Math.sin(rotation);
        ctx.beginPath();
        for (var i = 0; i < pts.length; i += 2) {
            var vx = pts[i];
            var vy = pts[i + 1];
            var rx = vx * cosR - vy * sinR;
            var ry = vx * sinR + vy * cosR;
            var x = cx + rx * radius;
            var y = cy + ry * radius;
            if (i === 0) ctx.moveTo(x, y);
            else ctx.lineTo(x, y);
        }
        ctx.closePath();
        ctx.fill();
    }

    function renderFrame(ctx, w, h) {
        if (loaderRoot.shapes.length === 0) return;
        var elapsedSec = loaderRoot.elapsed;
        var totalSteps = loaderRoot.shapes.length;
        var stepFloat = elapsedSec / loaderRoot.stepDuration;
        var stepIndex = Math.floor(stepFloat);
        var stepTime = elapsedSec - stepIndex * loaderRoot.stepDuration;

        var idxA = stepIndex % totalSteps;
        var idxB = (stepIndex + 1) % totalSteps;

        // Spring t may overshoot above 1.0 and settle back
        var t = loaderRoot.springStep(stepTime, 200.0, 0.6);
        var morphed = loaderRoot.lerpShapes(loaderRoot.shapes[idxA], loaderRoot.shapes[idxB], t);

        // Continuous base rotation plus a 90-degree spring kick per shape change
        var rotSpring = loaderRoot.springStep(stepTime, 180.0, 0.65);
        var rotation = elapsedSec * loaderRoot.baseSpinSpeed + (stepIndex + rotSpring) * loaderRoot.rotPerStep;

        var cx = w / 2;
        var cy = h / 2;

        ctx.clearRect(0, 0, w, h);

        // Contained style: filled circular background container behind the shape
        ctx.fillStyle = loaderRoot.containerColor;
        ctx.beginPath();
        ctx.arc(cx, cy, Math.min(w, h) * 0.45, 0, loaderRoot.TAU);
        ctx.fill();

        ctx.fillStyle = loaderRoot.color;
        loaderRoot.drawPolygon(ctx, morphed, cx, cy, Math.min(w, h) * 0.26, rotation);
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        smooth: true
        renderTarget: Canvas.Image

        onPaint: {
            loaderRoot.renderFrame(getContext("2d"), width, height);
        }
    }
}
