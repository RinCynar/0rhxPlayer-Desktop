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

    property int morphDuration: 550
    property real morphProgress: 0.0

    // 7 official Material Shapes: SoftBurst, Cookie9, Pentagon, Pill, Sunny, Cookie4, Oval
    property var shapes: []

    onMorphProgressChanged: {
        updateMorphGeometry();
    }

    onColorChanged: {
        if (canvas) canvas.requestPaint();
    }

    Component.onCompleted: {
        initShapes();
        updateMorphGeometry();
    }

    NumberAnimation {
        id: morphAnim
        target: loaderRoot
        property: "morphProgress"
        from: 0.0
        to: 7.0
        duration: loaderRoot.morphDuration * 7
        loops: Animation.Infinite
        running: loaderRoot.running
    }

    // Continuous slow ambient spin (360 degrees over 12 seconds)
    property real slowRotation: 0.0
    NumberAnimation {
        id: spinAnim
        target: loaderRoot
        property: "slowRotation"
        from: 0.0
        to: 360.0
        duration: 12000
        loops: Animation.Infinite
        running: loaderRoot.running
    }

    // 90-degree step pulse rotation with Easing.OutBack spring overshoot
    readonly property real pulseAngle: {
        var p = loaderRoot.morphProgress % 7.0;
        if (p < 0) p += 7.0;
        var idx = Math.floor(p);
        var frac = p - idx;

        // Active transition during first 72% of step interval
        var t = (frac < 0.72) ? (frac / 0.72) : 1.0;
        var s = 1.35; // OutBack tension coefficient
        var t1 = t - 1.0;
        var eased = (t < 1.0) ? (t1 * t1 * ((s + 1.0) * t1 + s) + 1.0) : 1.0;
        return idx * 90.0 + eased * 90.0;
    }

    // Elastic breathing scale
    scale: 1.0 + 0.045 * Math.sin(((loaderRoot.morphProgress % 1.0) < 0 ? 0 : (loaderRoot.morphProgress % 1.0)) * Math.PI)

    // --- Official Material Shapes geometry pipeline (androidx materialshapes port) ---
    // Pipeline: base vertices -> per-vertex CornerRounding as quadratic Bezier
    // corners (cut distance = r * tan((PI - cornerAngle) / 2), clamped to half
    // the adjacent edge length) -> Bezier flattening -> closed-polyline
    // arc-length resample to a uniform vertex count -> normalization to a
    // centered outline with maximum radius 1 for morphing and drawing.

    // Convert polar to cartesian coordinates
    function polarToCartesian(r, theta) {
        return { x: r * Math.cos(theta), y: r * Math.sin(theta) };
    }

    // Generate star polygon vertices (alternating outer/inner radius)
    function starVertices(numVerticesPerRadius, radius, innerRadius, centerX, centerY) {
        var result = [];
        for (var i = 0; i < numVerticesPerRadius; ++i) {
            var outer = polarToCartesian(radius, (Math.PI / numVerticesPerRadius) * 2 * i);
            result.push(centerX + outer.x, centerY + outer.y);
            var inner = polarToCartesian(innerRadius, (Math.PI / numVerticesPerRadius) * (2 * i + 1));
            result.push(centerX + inner.x, centerY + inner.y);
        }
        return result;
    }

    // Generate circle vertices (inscribed circle radius formula)
    function circleVertices(numVertices, radius, centerX, centerY) {
        var theta = Math.PI / numVertices;
        var polygonRadius = radius / Math.cos(theta);
        var result = [];
        for (var i = 0; i < numVertices; ++i) {
            var vertex = polarToCartesian(polygonRadius, (Math.PI / numVertices) * 2 * i);
            result.push(centerX + vertex.x, centerY + vertex.y);
        }
        return result;
    }

    // Rotate a vertex list about a center (Kotlin Matrix rotateZ)
    function rotateVertices(vertices, centerX, centerY, radians) {
        var cos = Math.cos(radians);
        var sin = Math.sin(radians);
        var result = [];
        for (var i = 0; i < vertices.length; i += 2) {
            var dx = vertices[i] - centerX;
            var dy = vertices[i + 1] - centerY;
            result.push(centerX + dx * cos - dy * sin, centerY + dx * sin + dy * cos);
        }
        return result;
    }

    // Scale a vertex list about a center (Kotlin Matrix scale)
    function scaleVertices(vertices, centerX, centerY, sx, sy) {
        var result = [];
        for (var i = 0; i < vertices.length; i += 2) {
            result.push(centerX + (vertices[i] - centerX) * sx,
                        centerY + (vertices[i + 1] - centerY) * sy);
        }
        return result;
    }

    // doRepeat(): repeat or mirror the point list around the center, carrying
    // each point's own rounding radius through (official .kt:94-128)
    function repeatPoints(points, radii, reps, centerX, centerY, mirroring) {
        var np = points.length / 2;
        var outPts = [];
        var outRadii = [];
        if (mirroring) {
            var angles = [];
            var distances = [];
            for (var k = 0; k < np; ++k) {
                angles.push(Math.atan2(points[k * 2 + 1] - centerY, points[k * 2] - centerX) * 180 / Math.PI);
                distances.push(Math.sqrt(Math.pow(points[k * 2] - centerX, 2) + Math.pow(points[k * 2 + 1] - centerY, 2)));
            }
            var actualReps = reps * 2;
            var sectionAngle = 360 / actualReps;
            for (var it = 0; it < actualReps; ++it) {
                for (var index = 0; index < np; ++index) {
                    var i = (it % 2 === 0) ? index : np - 1 - index;
                    if (i > 0 || it % 2 === 0) {
                        var aDeg = sectionAngle * it +
                            ((it % 2 === 0) ? angles[i] : sectionAngle - angles[i] + 2 * angles[0]);
                        var a = aDeg * Math.PI / 180;
                        outPts.push(centerX + distances[i] * Math.cos(a),
                                    centerY + distances[i] * Math.sin(a));
                        outRadii.push(radii[i]);
                    }
                }
            }
        } else {
            for (var it2 = 0; it2 < np * reps; ++it2) {
                var src = it2 % np;
                var rad = (Math.floor(it2 / np) * 360 / reps) * Math.PI / 180;
                var dx = points[src * 2] - centerX;
                var dy = points[src * 2 + 1] - centerY;
                var cos = Math.cos(rad);
                var sin = Math.sin(rad);
                outPts.push(centerX + dx * cos - dy * sin, centerY + dx * sin + dy * cos);
                outRadii.push(radii[src]);
            }
        }
        return { points: outPts, radii: outRadii };
    }

    // Replace each vertex with a flattened quadratic Bezier corner using the
    // vertex's own rounding radius; r = 0 keeps the sharp vertex
    function roundAndFlatten(vertices, radii) {
        var n = vertices.length / 2;
        var result = [];
        var segmentsPerCurve = 12;
        for (var i = 0; i < n; ++i) {
            var vx = vertices[i * 2];
            var vy = vertices[i * 2 + 1];
            var px = vertices[((i - 1 + n) % n) * 2];
            var py = vertices[((i - 1 + n) % n) * 2 + 1];
            var nx = vertices[((i + 1) % n) * 2];
            var ny = vertices[((i + 1) % n) * 2 + 1];
            var e1x = px - vx, e1y = py - vy;
            var e2x = nx - vx, e2y = ny - vy;
            var l1 = Math.sqrt(e1x * e1x + e1y * e1y);
            var l2 = Math.sqrt(e2x * e2x + e2y * e2y);
            var r = radii[i];
            if (r <= 0 || l1 <= 0 || l2 <= 0) {
                result.push(vx, vy);
                continue;
            }
            var u1x = e1x / l1, u1y = e1y / l1;
            var u2x = e2x / l2, u2y = e2y / l2;
            var cosA = u1x * u2x + u1y * u2y;
            if (cosA > 1) cosA = 1;
            if (cosA < -1) cosA = -1;
            var theta = Math.acos(cosA);
            var cut = r * Math.tan((Math.PI - theta) / 2);
            var maxCut = Math.min(l1, l2) / 2;
            if (cut > maxCut) cut = maxCut;
            var p0x = vx + u1x * cut, p0y = vy + u1y * cut;
            var p1x = vx + u2x * cut, p1y = vy + u2y * cut;
            for (var s = 1; s <= segmentsPerCurve; ++s) {
                var t = s / segmentsPerCurve;
                var mt = 1 - t;
                result.push(mt * mt * p0x + 2 * mt * t * vx + t * t * p1x,
                            mt * mt * p0y + 2 * mt * t * vy + t * t * p1y);
            }
        }
        return result;
    }

    // Resample a closed polyline to exactly targetCount points at uniform
    // arc-length intervals (no duplicated endpoint)
    function resampleClosedPolyline(points, targetCount) {
        var n = points.length / 2;
        if (n < 3) return points;
        var cum = [0];
        var total = 0;
        for (var i = 0; i < n; ++i) {
            var j = (i + 1) % n;
            var dx = points[j * 2] - points[i * 2];
            var dy = points[j * 2 + 1] - points[i * 2 + 1];
            total += Math.sqrt(dx * dx + dy * dy);
            cum.push(total);
        }
        if (total <= 0) return points;
        var result = [];
        var seg = 0;
        for (var s = 0; s < targetCount; ++s) {
            var d = total * s / targetCount;
            while (seg < n - 1 && cum[seg + 1] < d) ++seg;
            var segStart = cum[seg];
            var segLen = cum[seg + 1] - segStart;
            var t = segLen > 0 ? (d - segStart) / segLen : 0;
            var j2 = (seg + 1) % n;
            result.push(points[seg * 2] + t * (points[j2 * 2] - points[seg * 2]),
                        points[seg * 2 + 1] + t * (points[j2 * 2 + 1] - points[seg * 2 + 1]));
        }
        return result;
    }

    // normalized(): center the outline and scale it so its maximum extent
    // (half of width/height) becomes a radius of 1
    function normalizePoints(points) {
        var n = points.length / 2;
        var minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (var i = 0; i < n; ++i) {
            var x = points[i * 2];
            var y = points[i * 2 + 1];
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
        }
        var cx = (minX + maxX) / 2;
        var cy = (minY + maxY) / 2;
        var half = Math.max(maxX - minX, maxY - minY) / 2;
        if (half <= 0) half = 1;
        var scale = 1 / half;
        var result = [];
        for (var j = 0; j < n; ++j) {
            result.push((points[j * 2] - cx) * scale, (points[j * 2 + 1] - cy) * scale);
        }
        return result;
    }

    // Flatten corners, resample to the uniform morph vertex count, normalize
    function buildShape(vertices, radii) {
        return normalizePoints(resampleClosedPolyline(roundAndFlatten(vertices, radii), 144));
    }

    // softBurst: customPolygon 2 points, reps = 10 (.kt:21-29)
    function softBurstShape() {
        var repeated = repeatPoints([0.193, 0.277, 0.176, 0.055], [0.053, 0.053], 10, 0.5, 0.5, false);
        return buildShape(repeated.points, repeated.radii);
    }

    // cookie9: star 9, innerRadius 0.8, rounding 0.5, rotated -90 (.kt:32-39)
    function cookie9Shape() {
        var radii = [];
        for (var i = 0; i < 18; ++i) radii.push(0.5);
        var v = rotateVertices(starVertices(9, 1.0, 0.8, 0.5, 0.5), 0.5, 0.5, -Math.PI / 2);
        return buildShape(v, radii);
    }

    // pentagon: customPolygon 3 points, reps = 1, mirroring (.kt:42-52)
    function pentagonShape() {
        var repeated = repeatPoints([0.5, -0.009, 1.03, 0.365, 0.828, 0.97],
                                    [0.172, 0.164, 0.169], 1, 0.5, 0.5, true);
        return buildShape(repeated.points, repeated.radii);
    }

    // pill: customPolygon 3 points, reps = 2, mirroring (.kt:55-65)
    function pillShape() {
        var repeated = repeatPoints([0.961, 0.039, 1.001, 0.428, 1.0, 0.609],
                                    [0.426, 0, 1.0], 2, 0.5, 0.5, true);
        return buildShape(repeated.points, repeated.radii);
    }

    // sunny: star 8, innerRadius 0.8, rounding 0.15 (.kt:68-74)
    function sunnyShape() {
        var radii = [];
        for (var i = 0; i < 16; ++i) radii.push(0.15);
        return buildShape(starVertices(8, 1.0, 0.8, 0.5, 0.5), radii);
    }

    // cookie4: customPolygon 2 points, reps = 4 (.kt:77-85)
    function cookie4Shape() {
        var repeated = repeatPoints([1.237, 1.236, 0.5, 0.918], [0.258, 0.233], 4, 0.5, 0.5, false);
        return buildShape(repeated.points, repeated.radii);
    }

    // oval: circle scaled 1x0.64, rotated -45 (.kt:88-91)
    function ovalShape() {
        var radii = [];
        for (var i = 0; i < 8; ++i) radii.push(1.0);
        var v = circleVertices(8, 1.0, 0.5, 0.5);
        v = scaleVertices(v, 0.5, 0.5, 1.0, 0.64);
        v = rotateVertices(v, 0.5, 0.5, -Math.PI / 4);
        return buildShape(v, radii);
    }

    // Compute the 7 official shape outlines once (point arrays, not function refs)
    function initShapes() {
        shapes = [
            { "name": "SoftBurst", "points": softBurstShape() },
            { "name": "Cookie9",   "points": cookie9Shape() },
            { "name": "Pentagon",  "points": pentagonShape() },
            { "name": "Pill",      "points": pillShape() },
            { "name": "Sunny",     "points": sunnyShape() },
            { "name": "Cookie4",   "points": cookie4Shape() },
            { "name": "Oval",      "points": ovalShape() }
        ];
    }

    function updateMorphGeometry() {
        if (!canvas || shapes.length < 7) return;
        var p = loaderRoot.morphProgress % 7.0;
        if (p < 0) p += 7.0;
        var idxFrom = Math.floor(p);
        var idxTo = (idxFrom + 1) % 7;
        var rawFrac = p - idxFrom;

        // Smooth cubic step interpolation between adjacent shapes
        var t = rawFrac * rawFrac * (3.0 - 2.0 * rawFrac);

        var sFrom = shapes[idxFrom];
        var sTo = shapes[idxTo];

        // Interpolate arc-length-resampled point sets
        var resampled = resampleClosedPolyline(interpolatePoints(sFrom.points, sTo.points, t), 144);
        canvas.points = resampled;
        canvas.requestPaint();
    }

    // Interpolate between two point arrays
    function interpolatePoints(p1, p2, t) {
        var result = [];
        var n = Math.min(p1.length, p2.length);
        for (var i = 0; i < n; i += 2) {
            result.push((1.0 - t) * p1[i] + t * p2[i],
                        (1.0 - t) * p1[i + 1] + t * p2[i + 1]);
        }
        return result;
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        smooth: true
        renderTarget: Canvas.Image
        rotation: loaderRoot.pulseAngle + loaderRoot.slowRotation

        property var points: []

        Component.onCompleted: {
            requestPaint();
        }

        onPaint: {
            var ctx = getContext("2d");
            ctx.clearRect(0, 0, width, height);

            var cx = width / 2.0;
            var cy = height / 2.0;
            var R = Math.min(cx, cy) - 1.5;

            ctx.beginPath();
            // Draw the resampled polygon from interpolated point set
            var points = canvas.points;
            if (points && points.length > 0) {
                var firstX = cx + points[0] * R;
                var firstY = cy + points[1] * R;
                ctx.moveTo(firstX, firstY);
                for (var i = 2; i < points.length; i += 2) {
                    var x = cx + points[i] * R;
                    var y = cy + points[i + 1] * R;
                    ctx.lineTo(x, y);
                }
                ctx.closePath();
                ctx.fillStyle = loaderRoot.color;
                ctx.fill();
            }
        }
    }
}
