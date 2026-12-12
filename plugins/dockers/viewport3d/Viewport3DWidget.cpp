/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DWidget.h"

#include <QImage>
#include <QTabletEvent>
#include <QVector2D>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QWheelEvent>
#include <QtMath>

#include <kis_debug.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <KoPointerEvent.h>

#include "Viewport3DStrokeController.h"

namespace
{
enum AttributeLocation {
    AttrPosition = 0,
    AttrNormal = 1,
    AttrUV = 2,
    AttrBary = 3
};

// ---------------------------------------------------------------------------
// Shaders. A version header is prepended at runtime so the same source works
// on desktop GL 3.0 / 3.3 compat / 4.1 core and on GLES 3.0 (ANGLE).
// ---------------------------------------------------------------------------

const char *mainVertexSrc = R"(
in vec3 aPos;
in vec3 aNormal;
in vec2 aUV;
in vec3 aBary;

uniform mat4 uViewProj;
uniform mat4 uLightMatrix;

out vec3 vPos;
out vec3 vNormal;
out vec2 vUV;
out vec3 vBary;
out vec4 vLightPos;

void main()
{
    vPos = aPos;
    vNormal = aNormal;
    vUV = aUV;
    vBary = aBary;
    vLightPos = uLightMatrix * vec4(aPos, 1.0);
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

const char *mainFragmentSrc = R"(
in vec3 vPos;
in vec3 vNormal;
in vec2 vUV;
in vec3 vBary;
in vec4 vLightPos;

uniform sampler2D uTexture;
uniform sampler2D uShadowMap;
uniform int uMode;          // 0 lit, 1 flat, 2 wireframe, 3 unlit
uniform bool uHasTexture;
uniform bool uHasUVs;
uniform bool uSelected;
uniform vec3 uLightDir;     // direction towards the light
uniform vec3 uEye;
uniform float uShadowTexel;
uniform bool uStrokeActive;
uniform sampler2D uStrokeTex;   // premultiplied, screen space, row 0 = top
uniform vec2 uViewportSize;

DECLARE_FRAG_OUTPUT

float edgeFactor()
{
    vec3 d = fwidth(vBary);
    vec3 a = smoothstep(vec3(0.0), d * 1.25, vBary);
    return 1.0 - min(min(a.x, a.y), a.z);
}

float shadowFactor(vec3 n)
{
    vec3 p = vLightPos.xyz / vLightPos.w * 0.5 + 0.5;
    if (p.x <= 0.0 || p.x >= 1.0 || p.y <= 0.0 || p.y >= 1.0 || p.z >= 1.0) {
        return 1.0;
    }
    float bias = max(0.004 * (1.0 - dot(n, uLightDir)), 0.0008);
    float lit = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = texture(uShadowMap, p.xy + vec2(float(x), float(y)) * uShadowTexel).r;
            lit += (p.z - bias > d) ? 0.0 : 1.0;
        }
    }
    return lit / 9.0;
}

vec3 albedo()
{
    vec3 base = vec3(0.62);
    if (!uHasTexture || !uHasUVs) {
        return base;
    }
    // Krita image rows go top to bottom, UV v goes bottom to top.
    vec4 t = texture(uTexture, vec2(vUV.x, 1.0 - vUV.y));
    vec3 color = mix(base, t.rgb, t.a);
    if (uStrokeActive) {
        // live preview of the stroke being painted, seen through the camera
        vec2 s = gl_FragCoord.xy / uViewportSize;
        vec4 p = texture(uStrokeTex, vec2(s.x, 1.0 - s.y));
        vec3 v = normalize(uEye - vPos);
        float facing = smoothstep(0.05, 0.3, abs(dot(normalize(vNormal), v)));
        color = color * (1.0 - p.a * facing) + p.rgb * facing;
    }
    return color;
}

vec3 shade(vec3 n, vec3 color, float shadow)
{
    vec3 v = normalize(uEye - vPos);
    vec3 h = normalize(uLightDir + v);
    float diffuse = max(dot(n, uLightDir), 0.0) * shadow;
    float spec = pow(max(dot(n, h), 0.0), 48.0) * 0.12 * shadow;
    float hemi = 0.5 + 0.5 * n.y;
    vec3 ambient = mix(vec3(0.16, 0.15, 0.14), vec3(0.30, 0.32, 0.36), hemi);
    return color * (ambient + diffuse * vec3(0.85)) + vec3(spec);
}

void main()
{
    vec3 color;
    if (uMode == 2) {
        vec3 lineColor = uSelected ? vec3(1.0, 0.62, 0.20) : vec3(0.85);
        vec3 fill = gl_FrontFacing ? vec3(0.19) : vec3(0.15);
        color = mix(fill, lineColor, edgeFactor());
    } else {
        vec3 base = albedo();
        if (uMode == 3) {
            color = base;
        } else {
            vec3 n;
            float shadow = 1.0;
            if (uMode == 1) {
                n = normalize(cross(dFdx(vPos), dFdy(vPos)));
                if (dot(n, uEye - vPos) < 0.0) n = -n;
            } else {
                n = normalize(vNormal);
                if (!gl_FrontFacing) n = -n;
                shadow = shadowFactor(n);
            }
            color = shade(n, base, shadow);
        }
        if (uSelected) {
            vec3 v = normalize(uEye - vPos);
            float rim = pow(1.0 - abs(dot(normalize(vNormal), v)), 3.0);
            color = mix(color, vec3(1.0, 0.62, 0.20), 0.08 + 0.35 * rim);
        }
    }
    FRAG_COLOR = vec4(color, 1.0);
}
)";

const char *depthVertexSrc = R"(
in vec3 aPos;
uniform mat4 uLightMatrix;
void main()
{
    gl_Position = uLightMatrix * vec4(aPos, 1.0);
}
)";

const char *depthFragmentSrc = R"(
DECLARE_FRAG_OUTPUT
void main()
{
    FRAG_COLOR = vec4(1.0);
}
)";

const char *pickVertexSrc = R"(
in vec3 aPos;
in vec2 aUV;
uniform mat4 uViewProj;
out vec2 vUV;
void main()
{
    vUV = aUV;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

// pass 0 writes the mesh id, pass 1 writes the UV coordinate as two 16 bit values
const char *pickFragmentSrc = R"(
in vec2 vUV;
uniform int uPass;
uniform float uMeshId;
DECLARE_FRAG_OUTPUT

vec2 encode16(float x)
{
    float v = floor(clamp(x, 0.0, 1.0) * 65535.0 + 0.5);
    float hi = floor(v / 256.0);
    return vec2(hi, v - hi * 256.0) / 255.0;
}

void main()
{
    if (uPass == 0) {
        float id = uMeshId + 1.0;
        float hi = floor(id / 256.0);
        FRAG_COLOR = vec4(hi / 255.0, (id - hi * 256.0) / 255.0, 0.0, 1.0);
    } else {
        vec2 uv = fract(vUV);
        FRAG_COLOR = vec4(encode16(uv.x), encode16(uv.y));
    }
}
)";
// Projection bake: rasterizes the mesh in UV space and looks up the screen
// space stroke buffer through the camera that was active during the stroke.
const char *bakeVertexSrc = R"(
in vec3 aPos;
in vec3 aNormal;
in vec2 aUV;
uniform mat4 uViewProj;
out vec4 vClip;
out vec3 vPos;
out vec3 vNormal;
void main()
{
    vClip = uViewProj * vec4(aPos, 1.0);
    vPos = aPos;
    vNormal = aNormal;
    gl_Position = vec4(aUV * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char *bakeFragmentSrc = R"(
in vec4 vClip;
in vec3 vPos;
in vec3 vNormal;
uniform int uPass;              // 0 stroke, 1 coverage
uniform sampler2D uStrokeTex;   // premultiplied, row 0 = top
uniform sampler2D uDepthTex;    // scene depth seen by the camera
uniform vec3 uEye;
uniform float uNear;
uniform float uFar;
DECLARE_FRAG_OUTPUT

float linearDepth(float d)
{
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

void main()
{
    if (uPass == 1) {
        FRAG_COLOR = vec4(1.0);
        return;
    }
    if (vClip.w <= 0.0) discard;
    vec3 ndc = vClip.xyz / vClip.w;
    if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0) discard;
    vec2 s = ndc.xy * 0.5 + 0.5;

    float sceneDepth = linearDepth(texture(uDepthTex, s).r);
    float fragDepth = linearDepth(ndc.z * 0.5 + 0.5);
    if (fragDepth > sceneDepth * 1.01 + 0.002 * (uFar - uNear) / 100.0) discard; // hidden

    vec3 v = normalize(uEye - vPos);
    float facing = smoothstep(0.05, 0.3, abs(dot(normalize(vNormal), v)));

    vec4 p = texture(uStrokeTex, vec2(s.x, 1.0 - s.y));
    float a = p.a * facing;
    vec3 rgb = p.a > 0.0 ? p.rgb / p.a : vec3(0.0);
    FRAG_COLOR = vec4(rgb, a);
}
)";
} // namespace

struct Viewport3DWidget::GpuMesh
{
    QOpenGLVertexArrayObject vao;
    QOpenGLBuffer vbo {QOpenGLBuffer::VertexBuffer};
    int vertexCount {0};
};

Viewport3DWidget::Viewport3DWidget(QWidget *parent)
    : QOpenGLWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(160, 160);

    m_textureTimer.setSingleShot(true);
    m_textureTimer.setInterval(30);
    connect(&m_textureTimer, SIGNAL(timeout()), SLOT(slotFlushTextureUpdates()));
}

Viewport3DWidget::~Viewport3DWidget()
{
    if (context()) {
        disconnect(context(), nullptr, this, nullptr);
    }
    if (m_glReady) {
        makeCurrent();
        releaseMeshes();
        if (m_texture) glDeleteTextures(1, &m_texture);
        if (m_shadowTex) glDeleteTextures(1, &m_shadowTex);
        if (m_shadowFbo) glDeleteFramebuffers(1, &m_shadowFbo);
        m_mainProgram.reset();
        m_depthProgram.reset();
        m_pickProgram.reset();
        m_bakeProgram.reset();
        doneCurrent();
    }
}

// ---------------------------------------------------------------------------
// Model / state
// ---------------------------------------------------------------------------

void Viewport3DWidget::setModel(const Viewport3DModel &model)
{
    m_model = model;
    m_meshVisible = QVector<bool>(m_model.meshes.size(), true);
    m_selectedMesh = -1;
    m_meshesDirty = true;
    m_pickCacheValid = false;
    frameAll();
    if (!m_pendingTextureRect.isEmpty() && !m_textureTimer.isActive()) m_textureTimer.start();
    Q_EMIT selectedMeshChanged(-1);
}

void Viewport3DWidget::setViewMode(ViewMode mode)
{
    if (m_viewMode == mode) return;
    m_viewMode = mode;
    update();
}

bool Viewport3DWidget::isMeshVisible(int index) const
{
    return index >= 0 && index < m_meshVisible.size() && m_meshVisible[index];
}

void Viewport3DWidget::setMeshVisible(int index, bool visible)
{
    if (index < 0 || index >= m_meshVisible.size() || m_meshVisible[index] == visible) return;
    m_meshVisible[index] = visible;
    viewChanged();
}

void Viewport3DWidget::setSelectedMesh(int index)
{
    if (index < -1 || index >= m_model.meshes.size()) index = -1;
    if (m_selectedMesh == index) return;
    m_selectedMesh = index;
    update();
    Q_EMIT selectedMeshChanged(index);
}

void Viewport3DWidget::frameAll()
{
    if (m_model.isEmpty()) {
        m_target = QVector3D();
        m_sceneRadius = 1.0f;
    } else {
        m_target = (m_model.boundsMin + m_model.boundsMax) * 0.5f;
        m_sceneRadius = qMax(0.0001f, (m_model.boundsMax - m_model.boundsMin).length() * 0.5f);
    }
    m_distance = m_sceneRadius / qSin(qDegreesToRadians(22.5f)) * 1.05f;
    viewChanged();
}

// ---------------------------------------------------------------------------
// Document texture
// ---------------------------------------------------------------------------

void Viewport3DWidget::setImage(KisImageWSP image)
{
    if (m_image == image) return;

    if (m_image) {
        m_image->disconnect(this);
    }
    m_image = image;
    m_pendingTextureRect = QRect();
    m_textureNeedsRealloc = true;

    if (m_image) {
        // the image emits these from its worker threads
        connect(m_image, SIGNAL(sigImageUpdated(QRect)), this, SLOT(slotImageUpdated(QRect)), Qt::QueuedConnection);
        connect(m_image, SIGNAL(sigSizeChanged(QPointF,QPointF)), this, SLOT(slotImageSizeChanged()), Qt::QueuedConnection);
        m_pendingTextureRect = m_image->bounds();
        m_textureTimer.start();
    }
    update();
}

bool Viewport3DWidget::textureUpdatesWanted() const
{
    // Converting and uploading the document costs time on every brush dab.
    // Skip it while nobody can see the result; catch up when shown.
    return isVisible() && !m_model.isEmpty();
}

void Viewport3DWidget::slotImageUpdated(const QRect &rect)
{
    m_pendingTextureRect |= rect;
    if (textureUpdatesWanted() && !m_textureTimer.isActive()) m_textureTimer.start();
}

void Viewport3DWidget::showEvent(QShowEvent *event)
{
    QOpenGLWidget::showEvent(event);
    if (!m_pendingTextureRect.isEmpty() && !m_textureTimer.isActive()) m_textureTimer.start();
}

void Viewport3DWidget::slotImageSizeChanged()
{
    m_textureNeedsRealloc = true;
    if (m_image) m_pendingTextureRect = m_image->bounds();
    if (!m_textureTimer.isActive()) m_textureTimer.start();
}

void Viewport3DWidget::slotFlushTextureUpdates()
{
    if (!m_glReady || !textureUpdatesWanted()) return; // pending area is kept for later
    makeCurrent();
    uploadTexture(m_pendingTextureRect);
    doneCurrent();
    m_pendingTextureRect = QRect();
    update();
}

void Viewport3DWidget::uploadTexture(const QRect &requested)
{
    if (!m_image) {
        if (m_texture) {
            glDeleteTextures(1, &m_texture);
            m_texture = 0;
        }
        m_textureSize = QSize();
        return;
    }

    const QRect bounds = m_image->bounds();
    if (bounds.isEmpty()) return;

    QRect rect = requested & bounds;

    if (!m_texture || m_textureNeedsRealloc || m_textureSize != bounds.size()) {
        if (!m_texture) glGenTextures(1, &m_texture);
        glBindTexture(GL_TEXTURE_2D, m_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bounds.width(), bounds.height(), 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        m_textureSize = bounds.size();
        m_textureNeedsRealloc = false;
        rect = bounds;
    }

    if (rect.isEmpty()) return;

    // convertToQImage() with a null profile gives 8 bit sRGB, non-premultiplied
    KisPaintDeviceSP projection = m_image->projection();
    QImage img = projection->convertToQImage(nullptr, rect.x(), rect.y(), rect.width(), rect.height());
    img = img.convertToFormat(QImage::Format_RGBA8888);

    glBindTexture(GL_TEXTURE_2D, m_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, rect.x() - bounds.x(), rect.y() - bounds.y(),
                    img.width(), img.height(), GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
    glGenerateMipmap(GL_TEXTURE_2D);
}

// ---------------------------------------------------------------------------
// GL setup
// ---------------------------------------------------------------------------

QString Viewport3DWidget::shaderHeader() const
{
    const QSurfaceFormat fmt = context()->format();
    if (context()->isOpenGLES()) {
        return QStringLiteral("#version 300 es\nprecision highp float;\nprecision highp int;\n"
                              "#define DECLARE_FRAG_OUTPUT out vec4 fragColor;\n#define FRAG_COLOR fragColor\n");
    }
    if (fmt.version() >= qMakePair(3, 3)) {
        return QStringLiteral("#version 330\n"
                              "#define DECLARE_FRAG_OUTPUT out vec4 fragColor;\n#define FRAG_COLOR fragColor\n");
    }
    return QStringLiteral("#version 130\n#define DECLARE_FRAG_OUTPUT\n#define FRAG_COLOR gl_FragColor\n");
}

bool Viewport3DWidget::buildPrograms()
{
    const QByteArray header = shaderHeader().toLatin1();

    auto build = [&](QScopedPointer<QOpenGLShaderProgram> &program, const char *vs, const char *fs) {
        program.reset(new QOpenGLShaderProgram);
        bool ok = program->addShaderFromSourceCode(QOpenGLShader::Vertex, header + vs);
        ok = ok && program->addShaderFromSourceCode(QOpenGLShader::Fragment, header + fs);
        program->bindAttributeLocation("aPos", AttrPosition);
        program->bindAttributeLocation("aNormal", AttrNormal);
        program->bindAttributeLocation("aUV", AttrUV);
        program->bindAttributeLocation("aBary", AttrBary);
        ok = ok && program->link();
        if (!ok) {
            warnKrita << "Viewport3D: shader build failed:" << program->log();
        }
        return ok;
    };

    bool ok = build(m_mainProgram, mainVertexSrc, mainFragmentSrc);
    ok = build(m_depthProgram, depthVertexSrc, depthFragmentSrc) && ok;
    ok = build(m_pickProgram, pickVertexSrc, pickFragmentSrc) && ok;
    ok = build(m_bakeProgram, bakeVertexSrc, bakeFragmentSrc) && ok;
    return ok;
}

void Viewport3DWidget::initializeGL()
{
    initializeOpenGLFunctions();
    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [this]() {
        makeCurrent();
        releaseMeshes();
        if (m_texture) glDeleteTextures(1, &m_texture);
        if (m_shadowTex) glDeleteTextures(1, &m_shadowTex);
        if (m_shadowFbo) glDeleteFramebuffers(1, &m_shadowFbo);
        m_texture = m_shadowTex = m_shadowFbo = 0;
        m_pickCacheValid = false;
        doneCurrent();
        m_glReady = false;
    });

    m_glReady = buildPrograms();
    m_meshesDirty = true;
    m_textureNeedsRealloc = true;
    if (m_image) {
        m_pendingTextureRect = m_image->bounds();
        m_textureTimer.start();
    }
}

void Viewport3DWidget::releaseMeshes()
{
    qDeleteAll(m_gpuMeshes);
    m_gpuMeshes.clear();
}

void Viewport3DWidget::uploadMeshes()
{
    releaseMeshes();

    const int stride = Viewport3DMesh::FloatsPerVertex * sizeof(float);

    for (const Viewport3DMesh &mesh : std::as_const(m_model.meshes)) {
        GpuMesh *gpu = new GpuMesh;
        gpu->vertexCount = mesh.vertexCount;
        gpu->vao.create();
        QOpenGLVertexArrayObject::Binder binder(&gpu->vao);

        gpu->vbo.create();
        gpu->vbo.bind();
        gpu->vbo.allocate(mesh.vertices.constData(), mesh.vertices.size() * int(sizeof(float)));

        glEnableVertexAttribArray(AttrPosition);
        glVertexAttribPointer(AttrPosition, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(AttrNormal);
        glVertexAttribPointer(AttrNormal, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
        glEnableVertexAttribArray(AttrUV);
        glVertexAttribPointer(AttrUV, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(6 * sizeof(float)));
        glEnableVertexAttribArray(AttrBary);
        glVertexAttribPointer(AttrBary, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(8 * sizeof(float)));

        gpu->vbo.release();
        m_gpuMeshes.append(gpu);
    }
    m_meshesDirty = false;
}

void Viewport3DWidget::ensureShadowMap()
{
    if (m_shadowFbo) return;

    glGenTextures(1, &m_shadowTex);
    glBindTexture(GL_TEXTURE_2D, m_shadowTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, ShadowMapSize, ShadowMapSize, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &m_shadowFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_shadowTex, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        warnKrita << "Viewport3D: shadow framebuffer incomplete, shadows disabled";
    }
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
}

// ---------------------------------------------------------------------------
// Camera
// ---------------------------------------------------------------------------

QVector3D Viewport3DWidget::eyePosition() const
{
    const float yaw = qDegreesToRadians(m_yaw);
    const float pitch = qDegreesToRadians(m_pitch);
    const QVector3D dir(qCos(pitch) * qSin(yaw), qSin(pitch), qCos(pitch) * qCos(yaw));
    return m_target + dir * m_distance;
}

QMatrix4x4 Viewport3DWidget::viewMatrix() const
{
    QMatrix4x4 m;
    m.lookAt(eyePosition(), m_target, QVector3D(0, 1, 0));
    return m;
}

QMatrix4x4 Viewport3DWidget::projectionMatrix() const
{
    QMatrix4x4 m;
    const float aspect = float(qMax(1, width())) / float(qMax(1, height()));
    const float nearPlane = qMax(m_distance - m_sceneRadius * 2.0f, m_distance * 0.01f);
    const float farPlane = m_distance + m_sceneRadius * 4.0f;
    m.perspective(45.0f, aspect, nearPlane, farPlane);
    return m;
}

QVector3D Viewport3DWidget::lightDirection() const
{
    // key light above and to the left of the camera, follows the view
    const QMatrix4x4 inv = viewMatrix().inverted();
    const QVector3D right = inv.mapVector(QVector3D(1, 0, 0));
    const QVector3D up = inv.mapVector(QVector3D(0, 1, 0));
    const QVector3D back = inv.mapVector(QVector3D(0, 0, 1));
    return (-0.45f * right + 0.75f * up + 0.55f * back).normalized();
}

QMatrix4x4 Viewport3DWidget::lightMatrix() const
{
    const QVector3D dir = lightDirection();
    const QVector3D center = m_model.isEmpty() ? m_target : (m_model.boundsMin + m_model.boundsMax) * 0.5f;
    const float r = m_model.isEmpty() ? 1.0f : (m_model.boundsMax - m_model.boundsMin).length() * 0.5f;

    QVector3D up(0, 1, 0);
    if (qAbs(QVector3D::dotProduct(up, dir)) > 0.99f) up = QVector3D(0, 0, 1);

    QMatrix4x4 view;
    view.lookAt(center + dir * r * 2.0f, center, up);
    QMatrix4x4 proj;
    proj.ortho(-r, r, -r, r, r * 0.5f, r * 3.5f);
    return proj * view;
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

void Viewport3DWidget::resizeGL(int w, int h)
{
    Q_UNUSED(w);
    Q_UNUSED(h);
    m_pickCacheValid = false;
}

void Viewport3DWidget::viewChanged()
{
    m_pickCacheValid = false;
    update();
}

void Viewport3DWidget::drawMesh(int index)
{
    GpuMesh *gpu = m_gpuMeshes[index];
    QOpenGLVertexArrayObject::Binder binder(&gpu->vao);
    glDrawArrays(GL_TRIANGLES, 0, gpu->vertexCount);
}

void Viewport3DWidget::renderShadowMap(const QMatrix4x4 &light)
{
    ensureShadowMap();
    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo);
    glViewport(0, 0, ShadowMapSize, ShadowMapSize);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 4.0f);

    m_depthProgram->bind();
    m_depthProgram->setUniformValue("uLightMatrix", light);
    for (int i = 0; i < m_gpuMeshes.size(); ++i) {
        if (m_meshVisible[i]) drawMesh(i);
    }
    m_depthProgram->release();

    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
}

void Viewport3DWidget::paintGL()
{
    const qreal dpr = devicePixelRatioF();
    const int vw = int(width() * dpr);
    const int vh = int(height() * dpr);

    glClearColor(0.22f, 0.22f, 0.23f, 1.0f);
    glViewport(0, 0, vw, vh);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (!m_glReady || m_model.isEmpty()) return;
    if (m_meshesDirty) uploadMeshes();

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE); // models often have open or flipped geometry
    glDisable(GL_BLEND);

    const QMatrix4x4 light = lightMatrix();
    if (m_viewMode == Lit) {
        renderShadowMap(light);
        glViewport(0, 0, vw, vh);
    }

    const QMatrix4x4 viewProj = projectionMatrix() * viewMatrix();

    m_mainProgram->bind();
    m_mainProgram->setUniformValue("uViewProj", viewProj);
    m_mainProgram->setUniformValue("uLightMatrix", light);
    m_mainProgram->setUniformValue("uLightDir", lightDirection());
    m_mainProgram->setUniformValue("uEye", eyePosition());
    m_mainProgram->setUniformValue("uMode", int(m_viewMode));
    m_mainProgram->setUniformValue("uShadowTexel", 1.0f / ShadowMapSize);
    m_mainProgram->setUniformValue("uHasTexture", m_texture != 0);
    m_mainProgram->setUniformValue("uTexture", 0);
    m_mainProgram->setUniformValue("uShadowMap", 1);
    m_mainProgram->setUniformValue("uStrokeTex", 2);
    m_mainProgram->setUniformValue("uStrokeActive", m_projActive && m_strokeTex != 0);
    m_mainProgram->setUniformValue("uViewportSize", QVector2D(vw, vh));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_viewMode == Lit ? m_shadowTex : 0);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, m_projActive ? m_strokeTex : 0);
    glActiveTexture(GL_TEXTURE0);

    for (int i = 0; i < m_gpuMeshes.size(); ++i) {
        if (!m_meshVisible[i]) continue;
        m_mainProgram->setUniformValue("uSelected", i == m_selectedMesh);
        m_mainProgram->setUniformValue("uHasUVs", m_model.meshes[i].hasUVs);
        drawMesh(i);
    }
    m_mainProgram->release();

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_DEPTH_TEST);
}

void Viewport3DWidget::renderPickCache()
{
    makeCurrent();
    if (m_meshesDirty) uploadMeshes();

    const qreal dpr = devicePixelRatioF();
    const QSize size(qMax(1, int(width() * dpr)), qMax(1, int(height() * dpr)));
    QOpenGLFramebufferObject fbo(size, QOpenGLFramebufferObject::Depth);
    fbo.bind();
    glViewport(0, 0, size.width(), size.height());
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);

    const QMatrix4x4 viewProj = projectionMatrix() * viewMatrix();
    m_pickProgram->bind();
    m_pickProgram->setUniformValue("uViewProj", viewProj);

    QImage *targets[2] = {&m_pickIds, &m_pickUVs};
    for (int pass = 0; pass < 2; ++pass) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        m_pickProgram->setUniformValue("uPass", pass);
        for (int i = 0; i < m_gpuMeshes.size(); ++i) {
            if (!m_meshVisible[i]) continue;
            m_pickProgram->setUniformValue("uMeshId", float(i));
            drawMesh(i);
        }
        // rows come back bottom-up
        *targets[pass] = QImage(size, QImage::Format_RGBA8888);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, targets[pass]->bits());
    }
    m_pickProgram->release();
    fbo.release();
    glDisable(GL_DEPTH_TEST);
    doneCurrent();

    m_pickCacheValid = true;
}

Viewport3DWidget::PickResult Viewport3DWidget::pick(const QPointF &widgetPos)
{
    PickResult result;
    if (!m_glReady || m_model.isEmpty() || !QRectF(rect()).contains(widgetPos)) return result;

    if (!m_pickCacheValid) renderPickCache();

    const qreal dpr = devicePixelRatioF();
    const int w = m_pickIds.width();
    const int h = m_pickIds.height();
    const int px = qBound(0, int(widgetPos.x() * dpr), w - 1);
    const int py = qBound(0, h - 1 - int(widgetPos.y() * dpr), h - 1);

    const uchar *id = m_pickIds.constScanLine(py) + px * 4;
    const uchar *uv = m_pickUVs.constScanLine(py) + px * 4;
    const int meshId = id[0] * 256 + id[1];
    if (meshId > 0) {
        result.mesh = meshId - 1;
        result.u = (uv[0] * 256 + uv[1]) / 65535.0f;
        result.v = (uv[2] * 256 + uv[3]) / 65535.0f;
    }
    return result;
}

bool Viewport3DWidget::imagePosition(const PickResult &pick, QPointF *imagePos) const
{
    if (!pick.isValid() || !m_image || pick.mesh >= m_model.meshes.size() || !m_model.meshes[pick.mesh].hasUVs) {
        return false;
    }
    const QRect b = m_image->bounds();
    *imagePos = QPointF(b.x() + pick.u * b.width(), b.y() + (1.0 - pick.v) * b.height());
    return true;
}

// ---------------------------------------------------------------------------
// Projection painting
// ---------------------------------------------------------------------------

QSize Viewport3DWidget::strokeBufferSize() const
{
    const qreal dpr = devicePixelRatioF();
    return QSize(qMax(1, int(width() * dpr)), qMax(1, int(height() * dpr)));
}

bool Viewport3DWidget::beginProjectionStroke()
{
    if (!m_glReady || m_model.isEmpty()) return false;
    endProjectionStroke();

    makeCurrent();
    if (m_meshesDirty) uploadMeshes();

    m_strokeSize = strokeBufferSize();
    m_strokeViewProj = projectionMatrix() * viewMatrix();
    m_strokeEye = eyePosition();
    m_strokeNear = qMax(m_distance - m_sceneRadius * 2.0f, m_distance * 0.01f);
    m_strokeFar = m_distance + m_sceneRadius * 4.0f;

    // scene depth as seen by the camera, for occlusion during the bake
    glGenTextures(1, &m_strokeDepthTex);
    glBindTexture(GL_TEXTURE_2D, m_strokeDepthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, m_strokeSize.width(), m_strokeSize.height(), 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &m_strokeDepthFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_strokeDepthFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_strokeDepthTex, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    glViewport(0, 0, m_strokeSize.width(), m_strokeSize.height());
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClear(GL_DEPTH_BUFFER_BIT);
    m_depthProgram->bind();
    m_depthProgram->setUniformValue("uLightMatrix", m_strokeViewProj);
    for (int i = 0; i < m_gpuMeshes.size(); ++i) {
        if (m_meshVisible[i]) drawMesh(i);
    }
    m_depthProgram->release();
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());

    // empty stroke buffer
    glGenTextures(1, &m_strokeTex);
    glBindTexture(GL_TEXTURE_2D, m_strokeTex);
    QImage clear(m_strokeSize, QImage::Format_RGBA8888_Premultiplied);
    clear.fill(Qt::transparent);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_strokeSize.width(), m_strokeSize.height(), 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, clear.constBits());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    doneCurrent();

    m_projActive = true;
    update();
    return true;
}

void Viewport3DWidget::updateProjectionStroke(const QImage &image, const QRect &rect)
{
    if (!m_projActive || !m_strokeTex) return;
    const QRect r = rect & QRect(QPoint(), m_strokeSize);
    if (r.isEmpty()) return;

    QImage img = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (r != rect) {
        img = img.copy(r.translated(-rect.topLeft()));
    }

    makeCurrent();
    glBindTexture(GL_TEXTURE_2D, m_strokeTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, r.x(), r.y(), r.width(), r.height(), GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
    glBindTexture(GL_TEXTURE_2D, 0);
    doneCurrent();
    update();
}

namespace
{
// Grows painted texels into texels no triangle covers, so that bilinear
// filtering and mipmaps don't pull unpainted color in at UV seams.
void padAcrossSeams(QImage &paint, const QImage &coverage, const QRect &area, int iterations)
{
    const int w = paint.width();
    const int h = paint.height();
    const QRect bounds = area.adjusted(-iterations, -iterations, iterations, iterations) & QRect(0, 0, w, h);

    for (int it = 0; it < iterations; ++it) {
        QImage src = paint.copy();
        for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
            const uchar *cov = coverage.constScanLine(y);
            uchar *dst = paint.scanLine(y);
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                if (cov[x * 4 + 3] || dst[x * 4 + 3]) continue; // covered or already painted
                int best = -1;
                int bestAlpha = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = y + dy;
                    if (yy < 0 || yy >= h) continue;
                    const uchar *row = src.constScanLine(yy);
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx;
                        if (xx < 0 || xx >= w) continue;
                        const int a = row[xx * 4 + 3];
                        if (a > bestAlpha) {
                            bestAlpha = a;
                            best = yy * w + xx;
                        }
                    }
                }
                if (best >= 0) {
                    const uchar *s = src.constScanLine(best / w) + (best % w) * 4;
                    memcpy(dst + x * 4, s, 4);
                }
            }
        }
    }
}
} // namespace

QImage Viewport3DWidget::bakeProjectionStroke(const QSize &textureSize, QRect *bbox)
{
    if (bbox) *bbox = QRect();
    if (!m_projActive || textureSize.isEmpty()) return QImage();

    makeCurrent();
    GLint maxSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (textureSize.width() > maxSize || textureSize.height() > maxSize) {
        warnKrita << "Viewport3D: texture too large to bake on this GPU:" << textureSize << "max" << maxSize;
        doneCurrent();
        return QImage();
    }

    QOpenGLFramebufferObject fbo(textureSize, QOpenGLFramebufferObject::NoAttachment, GL_TEXTURE_2D, GL_RGBA8);
    fbo.bind();
    glViewport(0, 0, textureSize.width(), textureSize.height());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    m_bakeProgram->bind();
    m_bakeProgram->setUniformValue("uViewProj", m_strokeViewProj);
    m_bakeProgram->setUniformValue("uEye", m_strokeEye);
    m_bakeProgram->setUniformValue("uNear", m_strokeNear);
    m_bakeProgram->setUniformValue("uFar", m_strokeFar);
    m_bakeProgram->setUniformValue("uStrokeTex", 0);
    m_bakeProgram->setUniformValue("uDepthTex", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_strokeTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_strokeDepthTex);

    QImage result[2];
    for (int pass = 0; pass < 2; ++pass) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        m_bakeProgram->setUniformValue("uPass", pass);
        for (int i = 0; i < m_gpuMeshes.size(); ++i) {
            if (!m_meshVisible[i] || !m_model.meshes[i].hasUVs) continue;
            drawMesh(i);
        }
        result[pass] = QImage(textureSize, QImage::Format_RGBA8888);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, textureSize.width(), textureSize.height(), GL_RGBA, GL_UNSIGNED_BYTE, result[pass].bits());
    }

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    m_bakeProgram->release();
    fbo.release();
    doneCurrent();

    // GL rows are bottom-up (v = 0 first), image rows are top-down
    QImage paint = result[0].mirrored(false, true);
    const QImage coverage = result[1].mirrored(false, true);

    int x0 = textureSize.width(), y0 = textureSize.height(), x1 = -1, y1 = -1;
    for (int y = 0; y < paint.height(); ++y) {
        const uchar *row = paint.constScanLine(y);
        for (int x = 0; x < paint.width(); ++x) {
            if (row[x * 4 + 3]) {
                x0 = qMin(x0, x); x1 = qMax(x1, x);
                y0 = qMin(y0, y); y1 = qMax(y1, y);
            }
        }
    }
    if (x1 < 0) return QImage();

    const int padding = 4;
    QRect touched(QPoint(x0, y0), QPoint(x1, y1));
    padAcrossSeams(paint, coverage, touched, padding);
    touched = touched.adjusted(-padding, -padding, padding, padding) & paint.rect();
    if (bbox) *bbox = touched;
    return paint;
}

void Viewport3DWidget::endProjectionStroke()
{
    if (!m_projActive && !m_strokeTex) return;
    if (m_glReady) {
        makeCurrent();
        if (m_strokeTex) glDeleteTextures(1, &m_strokeTex);
        if (m_strokeDepthTex) glDeleteTextures(1, &m_strokeDepthTex);
        if (m_strokeDepthFbo) glDeleteFramebuffers(1, &m_strokeDepthFbo);
        doneCurrent();
    }
    m_strokeTex = m_strokeDepthTex = m_strokeDepthFbo = 0;
    m_projActive = false;
    update();
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void Viewport3DWidget::setStrokeController(Viewport3DStrokeController *controller)
{
    m_strokeController = controller;
}

void Viewport3DWidget::setPaintingEnabled(bool enabled)
{
    m_paintingEnabled = enabled;
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
}

namespace
{
KoPointerEvent *makePointerEvent(QEvent *event, const QPointF &imagePos)
{
    if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove || event->type() == QEvent::TabletRelease) {
        return new KoPointerEvent(static_cast<QTabletEvent*>(event), imagePos);
    }
    return new KoPointerEvent(static_cast<QMouseEvent*>(event), imagePos);
}
} // namespace

bool Viewport3DWidget::paintPress(const QPointF &pos, QEvent *event)
{
    if (!m_strokeController || !m_paintingEnabled || m_model.isEmpty()) return false;

    if (m_strokeController->mode() == Viewport3DStrokeController::Projection) {
        const QPointF screen = pos * devicePixelRatioF();
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, screen));
        m_strokeOnSurface = m_strokeController->beginProjection(ev.data(), screen);
        return m_strokeOnSurface;
    }

    QPointF imagePos;
    m_strokeOnSurface = false;
    if (imagePosition(pick(pos), &imagePos)) {
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, imagePos));
        m_strokeOnSurface = m_strokeController->begin(ev.data(), imagePos);
        if (!m_strokeOnSurface) return false; // nothing paintable, fall back to navigation
        m_lastStrokeImagePos = imagePos;
    }
    // pressing on empty space still starts a stroke gesture: it begins once
    // the cursor reaches the model
    return true;
}

void Viewport3DWidget::paintMove(const QPointF &pos, QEvent *event)
{
    if (m_strokeController->mode() == Viewport3DStrokeController::Projection) {
        if (!m_strokeOnSurface) return;
        const QPointF screen = pos * devicePixelRatioF();
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, screen));
        m_strokeController->move(ev.data(), screen);
        return;
    }

    QPointF imagePos;
    if (!imagePosition(pick(pos), &imagePos)) {
        // left the model: lift the brush
        if (m_strokeOnSurface) {
            m_strokeController->end();
            m_strokeOnSurface = false;
        }
        return;
    }

    QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, imagePos));

    // Crossing a UV seam jumps across the texture. Restart the stroke there
    // instead of drawing a line through unrelated texture islands.
    const QRect b = m_image->bounds();
    const qreal seamJump = qMax<qreal>(32.0, 0.06 * qMax(b.width(), b.height()));
    const bool jumped = m_strokeOnSurface && QLineF(m_lastStrokeImagePos, imagePos).length() > seamJump;

    if (!m_strokeOnSurface || jumped) {
        if (jumped) m_strokeController->end();
        m_strokeOnSurface = m_strokeController->begin(ev.data(), imagePos);
    } else {
        m_strokeController->move(ev.data(), imagePos);
    }
    m_lastStrokeImagePos = imagePos;
}

void Viewport3DWidget::paintRelease()
{
    if (m_strokeOnSurface && m_strokeController) {
        m_strokeController->end();
    }
    m_strokeOnSurface = false;
}

// ---------------------------------------------------------------------------
// Input: LMB paints on the model (or orbits when painting is off),
//        MMB or Alt+LMB orbit, Shift+MMB or RMB pan, wheel zoom,
//        Ctrl+click selects the mesh under the cursor, F frames the model.
// ---------------------------------------------------------------------------

void Viewport3DWidget::mousePressEvent(QMouseEvent *event)
{
    m_lastMousePos = event->pos();
    m_pressPos = event->pos();
    const bool alt = event->modifiers() & Qt::AltModifier;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const bool ctrl = event->modifiers() & Qt::ControlModifier;

    if (event->button() == Qt::MiddleButton || (event->button() == Qt::LeftButton && alt)) {
        m_drag = shift ? Drag::Pan : Drag::Orbit;
    } else if (event->button() == Qt::RightButton) {
        m_drag = Drag::Pan;
    } else if (event->button() == Qt::LeftButton) {
        if (!ctrl && paintPress(event->localPos(), event)) {
            m_drag = Drag::Paint;
        } else {
            m_drag = Drag::Click;
        }
    }
    event->accept();
}

void Viewport3DWidget::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint delta = event->pos() - m_lastMousePos;
    m_lastMousePos = event->pos();

    if (m_drag == Drag::Paint) {
        paintMove(event->localPos(), event);
        event->accept();
        return;
    }

    if (m_drag == Drag::Click && (event->pos() - m_pressPos).manhattanLength() > 4) {
        // left drag that is not painting orbits
        m_drag = Drag::Orbit;
    }

    if (m_drag == Drag::Orbit) {
        m_yaw -= delta.x() * 0.4f;
        m_pitch = qBound(-89.0f, m_pitch + delta.y() * 0.4f, 89.0f);
        viewChanged();
    } else if (m_drag == Drag::Pan) {
        const QMatrix4x4 inv = viewMatrix().inverted();
        const QVector3D right = inv.mapVector(QVector3D(1, 0, 0));
        const QVector3D up = inv.mapVector(QVector3D(0, 1, 0));
        const float scale = 2.0f * m_distance * qTan(qDegreesToRadians(22.5f)) / qMax(1, height());
        m_target += (-delta.x() * right + delta.y() * up) * scale;
        viewChanged();
    }
    event->accept();
}

void Viewport3DWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_drag == Drag::Paint) {
        paintRelease();
    } else if (m_drag == Drag::Click && event->button() == Qt::LeftButton) {
        setSelectedMesh(pick(event->localPos()).mesh);
    }
    m_drag = Drag::None;
    event->accept();
}

void Viewport3DWidget::tabletEvent(QTabletEvent *event)
{
    // Only the pen tip paints. Everything else (navigation with pen buttons)
    // goes through the synthesized mouse events.
    switch (event->type()) {
    case QEvent::TabletPress:
        if (event->button() == Qt::LeftButton && !(event->modifiers() & (Qt::AltModifier | Qt::ControlModifier))
                && paintPress(event->posF(), event)) {
            m_tabletDown = true;
            m_drag = Drag::Paint;
            event->accept();
            return;
        }
        break;
    case QEvent::TabletMove:
        if (m_tabletDown) {
            paintMove(event->posF(), event);
            event->accept();
            return;
        }
        break;
    case QEvent::TabletRelease:
        if (m_tabletDown) {
            paintRelease();
            m_tabletDown = false;
            m_drag = Drag::None;
            event->accept();
            return;
        }
        break;
    default:
        break;
    }
    event->ignore();
}

void Viewport3DWidget::wheelEvent(QWheelEvent *event)
{
    if (m_projActive) { // the camera is frozen while a stroke is projected
        event->accept();
        return;
    }
    const float steps = event->angleDelta().y() / 120.0f;
    m_distance = qBound(m_sceneRadius * 0.05f, m_distance * float(qPow(0.85f, steps)), m_sceneRadius * 50.0f);
    viewChanged();
    event->accept();
}

void Viewport3DWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_F) {
        frameAll();
        event->accept();
        return;
    }
    QOpenGLWidget::keyPressEvent(event);
}
