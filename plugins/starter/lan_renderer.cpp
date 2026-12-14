#include "starter.hpp"

#include <QColor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMatrix4x4>
#include <QPainter>
#include <QResource>
#include <QVector3D>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

static void initLanMeshResource() { Q_INIT_RESOURCE(lan_mesh); }

namespace bestie::starter {
namespace {
// The shipped mesh has a full ear sweep radius under 1.89 model units.
// Reserve room for that sweep, root lift/squash and the outline at any view angle.
constexpr int center = avatarCanvasSize / 2;
constexpr float rasterScale = 1.5f;
constexpr int width = int(avatarCanvasSize * rasterScale), height = width;
enum Joint { root, body, leftEar, rightEar, leftEye, rightEye, jointCount };
constexpr std::array jointNames{"root", "body", "ear.L", "ear.R", "eye.L", "eye.R"};
constexpr std::array parents{-1, int(root), int(body), int(body), int(body), int(body)};
using Triangle = std::array<int, 3>;
struct Part {
    Joint joint;
    QColor color;
    bool inward, emissive;
    std::vector<QVector3D> vertices;
    std::vector<Triangle> triangles;
};
struct Model {
    std::array<QVector3D, jointCount> pivots;
    std::array<QVector3D, jointCount> hingeAxes;
    std::array<float, jointCount> openDegrees{};
    std::vector<Part> parts;
};
std::optional<QVector3D> point(const QJsonValue& value) {
    const auto a = value.toArray();
    if (a.size() != 3) return std::nullopt;
    for (const auto& x : a)
        if (!x.isDouble() || !std::isfinite(x.toDouble()) || std::abs(x.toDouble()) > 2) return std::nullopt;
    return QVector3D(float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()));
}
std::optional<Model> loadBundledModel() {
    initLanMeshResource();
    QFile input(":/bestie/starter/lan-mesh.json");
    if (!input.open(QIODevice::ReadOnly) || input.size() > 384 * 1024) return std::nullopt;
    const auto data = QJsonDocument::fromJson(input.readAll()).object();
    if (data.value("format") != "bestie.lan-mesh.v3") return std::nullopt;
    const auto bones = data.value("bones").toObject();
    Model model;
    for (int i = 0; i < jointCount; ++i) {
        const auto bone = bones.value(QLatin1StringView(jointNames[i])).toObject();
        auto pivot = point(bone.value("pivot"));
        const auto parent = bone.value("parent").toString();
        if (!pivot || (i == root ? !parent.isEmpty() : parent != QLatin1StringView(jointNames[parents[i]]))) return std::nullopt;
        model.pivots[i] = *pivot;
        if (i == leftEar || i == rightEar) {
            const auto angle = bone.value("openDegrees").toDouble();
            const auto axis = point(bone.value("axis"));
            if (!axis || std::abs(axis->lengthSquared() - 1.f) > .001f || angle <= 0 || angle > 155) return std::nullopt;
            model.hingeAxes[i] = *axis;
            model.openDegrees[i] = float(angle);
        }
    }
    const auto parts = data.value("parts").toArray();
    if (parts.isEmpty() || parts.size() > 24) return std::nullopt;
    int vertexBudget = 8000, faceBudget = 16000;
    for (const auto& value : parts) {
        const auto source = value.toObject();
        const auto name = source.value("bone").toString();
        int joint = 0;
        while (joint < jointCount && name != QLatin1StringView(jointNames[joint])) ++joint;
        const QColor color(source.value("color").toString());
        if (joint == jointCount || !color.isValid() || color.alpha() != 255) return std::nullopt;
        Part part{Joint(joint), color, source.value("inward").toBool(), source.value("emission").toInt() == 1, {}, {}};
        const auto vertices = source.value("vertices").toArray(), faces = source.value("triangles").toArray();
        if (vertices.isEmpty() || faces.isEmpty() || vertices.size() > vertexBudget || faces.size() > faceBudget)
            return std::nullopt;
        vertexBudget -= int(vertices.size()); faceBudget -= int(faces.size());
        for (const auto& value : vertices) {
            const auto v = point(value);
            if (!v) return std::nullopt;
            part.vertices.push_back(*v);
        }
        for (const auto& value : faces) {
            const auto face = value.toArray();
            if (face.size() != 3) return std::nullopt;
            Triangle tri;
            for (int i = 0; i < 3; ++i) {
                tri[i] = face[i].toInt(-1);
                if (tri[i] < 0 || tri[i] >= vertices.size()) return std::nullopt;
            }
            part.triangles.push_back(tri);
        }
        model.parts.push_back(std::move(part));
    }
    return model;
}

float bound(qreal value, qreal lo, qreal hi) {
    return float(std::isfinite(value) ? std::clamp(value, lo, hi) : 0.0);
}

std::array<QMatrix4x4, jointCount> joints(const Model& model, const Pose& pose, const AvatarView& view) {
    std::array<QMatrix4x4, jointCount> m;
    for (int i = 0; i < jointCount; ++i) {
        if (i != root) m[i] = m[parents[i]];
        auto& matrix = m[i];
        const auto pivot = model.pivots[i];
        if (i == leftEye || i == rightEye) {
            matrix.rotate(5 * bound(pose.lookX, -1, 1), 0, 0, 1);
            matrix.rotate(-4 * bound(pose.lookY, -1, 1), 1, 0, 0);
        }
        matrix.translate(pivot);
        if (i == root) {
            matrix.translate(0, 0, bound(pose.lift, 0, .16));
            const auto s = bound(pose.squash, -.16, .10);
            matrix.scale(1 - s * .5f, 1 - s * .5f, 1 + s);
        } else if (i == body) {
            matrix.rotate(view.rolling);
            matrix.rotate(bound(pose.roll, -22, 22), 0, 1, 0);
            matrix.rotate(bound(pose.pitch, -14, 14), 1, 0, 0);
            matrix.rotate(bound(pose.yaw, -25, 25), 0, 0, 1);
        } else if (i == leftEar || i == rightEar) {
            matrix.rotate(model.openDegrees[i] * bound(i == leftEar ? pose.earLeft : pose.earRight, 0, 1), model.hingeAxes[i]);
        } else {
            const auto blink = bound(i == leftEye ? pose.blinkLeft : pose.blinkRight, 0, 1);
            matrix.scale(1, 1, 1 - .89f * blink);
        }
        matrix.translate(-pivot);
    }
    return m;
}

struct Vertex { float x, y, depth, shade; };
struct RasterFrame {
    QImage image{width, height, QImage::Format_ARGB32_Premultiplied};
    std::vector<float> depth = std::vector<float>(width * height, -std::numeric_limits<float>::infinity());
    std::vector<unsigned char> glow = std::vector<unsigned char>(width * height);
};
float edge(const Vertex& a, const Vertex& b, float x, float y) {
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}
void raster(RasterFrame& frame, const std::vector<Vertex>& v,
            const Triangle& tri, const Part& part) {
    const auto& color = part.color;
    const auto& a = v[tri[0]]; const auto& b = v[tri[1]]; const auto& c = v[tri[2]];
    const float area = edge(a, b, c.x, c.y);
    // All faces are wound outward; the viewport flips the vertical axis.
    if (area < .0001f) return;
    const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}))));
    const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))));
    const int x1 = std::min(width - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
    const int y1 = std::min(height - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
    const float inv = 1 / area;
    for (int y = y0; y <= y1; ++y) {
        auto* row = reinterpret_cast<QRgb*>(frame.image.scanLine(y));
        for (int x = x0; x <= x1; ++x) {
            const float u = edge(b, c, x + .5f, y + .5f) * inv;
            const float w = edge(a, b, x + .5f, y + .5f) * inv;
            const float q = 1 - u - w;
            if (std::min({u, q, w}) < -.00001f) continue;
            const float z = u * a.depth + q * b.depth + w * c.depth;
            const int i = y * width + x;
            auto& current = frame.depth[i];
            if (z <= current) continue;
            current = z;
            frame.glow[i] = part.emissive;
            const float s = u * a.shade + q * b.shade + w * c.shade;
            const auto shade = [s](int channel) { return std::min(255, int(channel * s + .5f)); };
            row[x] = qRgb(shade(color.red()), shade(color.green()), shade(color.blue()));
        }
    }
}

QImage render(const Model& model, const Pose& pose, const AvatarView& view, QPointF* bodyCenter) {
    RasterFrame frame;
    frame.image.fill(Qt::transparent);
    const auto transforms = joints(model, pose, view);
    QMatrix4x4 camera;
    camera.rotate(4 + bound(view.pitch, -85, 85), 1, 0, 0);
    camera.rotate(bound(view.yaw, -360, 360), 0, 0, 1);
    if (bodyCenter) {
        const auto p = (camera * transforms[body]).map(QVector3D{});
        *bodyCenter = QPointF(center + avatarBallRadius * p.x(), center - avatarBallRadius * p.z());
    }
    const auto light = QVector3D(-.48f, -.83f, .74f).normalized();
    const float glow = bound(pose.eyeGlow, 0, 1);
    for (const auto& part : model.parts) {
        const auto matrix = camera * transforms[part.joint];
        std::vector<Vertex> projected;
        projected.reserve(part.vertices.size());
        for (const auto& position : part.vertices) {
            const auto p = matrix.map(position);
            const auto n = matrix.mapVector(position * (part.inward ? -1 : 1)).normalized();
            const auto lambert = std::max(0.f, QVector3D::dotProduct(n, light));
            const auto shade = part.emissive ? .80f + .53f * glow
                                            : .73f + .25f * lambert + .13f * lambert * lambert * lambert;
            projected.push_back({(center + float(avatarBallRadius) * p.x()) * rasterScale,
                                 (center - float(avatarBallRadius) * p.z()) * rasterScale, -p.y(), shade});
        }
        for (const auto& face : part.triangles) raster(frame, projected, face, part);
    }
    // Bloom samples only lamp pixels that survived depth testing, including in rear views.
    constexpr int halo = 7;
    for (int y = halo; y < height - halo; ++y) {
        for (int x = halo; x < width - halo; ++x) {
            const int i = y * width + x;
            if (!frame.glow[i]) continue;
            for (int dy = -halo; dy <= halo; ++dy) {
                auto* glowRow = reinterpret_cast<QRgb*>(frame.image.scanLine(y + dy));
                for (int dx = -halo; dx <= halo; ++dx) {
                    const int j = i + dy * width + dx;
                    if (frame.glow[j] || !std::isfinite(frame.depth[j])) continue;
                    const float a = glow * std::max(0.f, 1.f - (dx*dx+dy*dy) / float(halo*halo));
                    auto& pixel = glowRow[x + dx];
                    pixel = qRgb(std::min(255, qRed(pixel) + int(a * 3.2f)),
                                 std::min(255, qGreen(pixel) + int(a * 1.1f)), qBlue(pixel));
                }
            }
        }
    }
    // One pixel of dark ink around the visible 3D silhouette. Use depth rather
    // than scanning the modified image so the outline never grows inward.
    for (int y = 1; y < height - 1; ++y) {
        auto* row = reinterpret_cast<QRgb*>(frame.image.scanLine(y));
        for (int x = 1; x < width - 1; ++x) {
            const int i = y * width + x;
            if (!std::isfinite(frame.depth[i]) && (std::isfinite(frame.depth[i - 1]) || std::isfinite(frame.depth[i + 1]) ||
                std::isfinite(frame.depth[i - width]) || std::isfinite(frame.depth[i + width]))) row[x] = qRgb(42, 54, 26);
        }
    }
    return frame.image;
}
} // namespace

QImage renderAvatar(const Pose& pose, const AvatarView& view, QPointF* bodyCenter) {
    static const auto model = loadBundledModel();
    return model ? render(*model, pose, view, bodyCenter) : QImage{};
}

void drawAvatar(QPainter& painter, const Pose& pose, const AvatarView& view) {
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRect(0, 0, avatarCanvasSize, avatarCanvasSize), renderAvatar(pose, view));
    painter.restore();
}
} // namespace bestie::starter
