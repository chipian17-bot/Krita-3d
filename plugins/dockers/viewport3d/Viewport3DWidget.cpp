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
#include <QPainter>
#include <cmath>

#include <klocalizedstring.h>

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

uniform sampler2D uTexture;     // color map
uniform sampler2D uShadowMap;
uniform sampler2D uRoughTex;    // roughness in red
uniform sampler2D uEmitTex;     // emission color
uniform sampler2D uMetalTex;    // metallic in red
uniform sampler2D uHeightTex;   // height in red, 50% gray = flat
uniform int uMode;          // 0 lit, 1 flat, 2 wireframe, 3 unlit
uniform bool uHasTexture;
uniform bool uHasRough;
uniform bool uHasEmit;
uniform bool uHasMetal;
uniform bool uHasHeight;
uniform float uBumpScale;   // world units of height for the full 0..1 range
uniform bool uHasUVs;
uniform bool uEnvLight;
uniform bool uOrtho;
uniform vec3 uViewDir;      // towards the camera, for orthographic views
uniform vec3 uLightDir;     // direction towards the light
uniform vec3 uEye;
uniform float uShadowTexel;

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

// Krita image rows go top to bottom, UV v goes bottom to top.
vec2 texCoord()
{
    return vec2(vUV.x, 1.0 - vUV.y);
}

vec3 albedo()
{
    vec3 base = vec3(0.62);
    if (!uHasTexture || !uHasUVs) {
        return base;
    }
    vec4 t = texture(uTexture, texCoord());
    return mix(base, t.rgb, t.a);
}

float roughness()
{
    if (!uHasRough || !uHasUVs) return 0.5;
    vec4 t = texture(uRoughTex, texCoord());
    return clamp(mix(0.5, t.r, t.a), 0.04, 1.0);
}

float metallic()
{
    if (!uHasMetal || !uHasUVs) return 0.0;
    vec4 t = texture(uMetalTex, texCoord());
    return clamp(t.r * t.a, 0.0, 1.0);
}

vec3 emission()
{
    if (!uHasEmit || !uHasUVs) return vec3(0.0);
    vec4 t = texture(uEmitTex, texCoord());
    return t.rgb * t.a;
}

// Height as bumps: perturbs the normal from screen-space derivatives of
// the height and the surface position (Mikkelsen 2010), no tangents needed.
vec3 bumpedNormal(vec3 n)
{
    if (!uHasHeight || !uHasUVs || uBumpScale <= 0.0) return n;
    vec4 t = texture(uHeightTex, texCoord());
    float h = mix(0.5, t.r, t.a) * uBumpScale;
    vec3 dpdx = dFdx(vPos);
    vec3 dpdy = dFdy(vPos);
    float dhdx = dFdx(h);
    float dhdy = dFdy(h);
    vec3 r1 = cross(dpdy, n);
    vec3 r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    if (abs(det) < 1e-12) return n;
    vec3 grad = sign(det) * (dhdx * r1 + dhdy * r2);
    return normalize(abs(det) * n - grad);
}

// soft studio environment: warm ground, bright horizon, cool sky
vec3 environment(vec3 d)
{
    float y = d.y;
    vec3 ground = vec3(0.20, 0.18, 0.16);
    vec3 horizon = vec3(0.62, 0.61, 0.60);
    vec3 sky = vec3(0.55, 0.65, 0.80);
    vec3 c = y >= 0.0 ? mix(horizon, sky, pow(y, 0.6)) : mix(horizon, ground, pow(-y, 0.4));
    // a broad softbox up front and above
    c += vec3(0.5) * smoothstep(0.75, 1.0, dot(d, normalize(vec3(0.3, 0.8, 0.5))));
    return c;
}

// environment seen through a rough surface: blurrier and closer to the average
vec3 environmentRough(vec3 r, vec3 n, float rough)
{
    vec3 d = normalize(mix(r, n, rough * rough));
    vec3 sharp = environment(d);
    vec3 blurred = (environment(d) + environment(normalize(d + vec3(0.35, 0.0, 0.0)))
                    + environment(normalize(d + vec3(-0.35, 0.0, 0.0)))
                    + environment(normalize(d + vec3(0.0, 0.35, 0.0)))) * 0.25;
    return mix(sharp, blurred, rough);
}

const float PI = 3.14159265;

// metallic / roughness PBR: GGX, Smith-Schlick, Schlick Fresnel
vec3 shade(vec3 n, vec3 baseColor, float shadow, float rough, float metal)
{
    vec3 v = uOrtho ? uViewDir : normalize(uEye - vPos);
    vec3 l = uLightDir;
    vec3 h = normalize(l + v);
    float ndl = max(dot(n, l), 0.0);
    float ndv = max(dot(n, v), 1e-4);
    float ndh = max(dot(n, h), 0.0);
    float vdh = max(dot(v, h), 0.0);

    vec3 f0 = mix(vec3(0.04), baseColor, metal);
    vec3 diffuseColor = baseColor * (1.0 - metal);

    float a = rough * rough;
    float a2 = a * a;
    float dd = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (ndv / (ndv * (1.0 - k) + k)) * (ndl / (ndl * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
    vec3 specular = D * G * F / max(4.0 * ndv * ndl, 1e-4);

    vec3 lightColor = vec3(2.6);
    vec3 direct = (diffuseColor / PI * (1.0 - F) + specular) * lightColor * ndl * shadow;

    vec3 ambient;
    if (uEnvLight) {
        // split-sum approximation of the environment BRDF (Karis)
        vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
        vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
        vec4 rr = rough * c0 + c1;
        float a004 = min(rr.x * rr.x, exp2(-9.28 * ndv)) * rr.x + rr.y;
        vec2 ab = vec2(-1.04, 1.04) * a004 + rr.zw;
        vec3 envSpec = environmentRough(reflect(-v, n), n, rough) * (f0 * ab.x + ab.y);
        ambient = diffuseColor * environment(n) * 0.55 + envSpec * 0.8;
    } else {
        float hemi = 0.5 + 0.5 * n.y;
        ambient = (diffuseColor + f0 * 0.5) * mix(vec3(0.16, 0.15, 0.14), vec3(0.30, 0.32, 0.36), hemi);
    }
    return direct + ambient;
}

void main()
{
    vec3 color;
    if (uMode == 2) {
        vec3 lineColor = vec3(0.85);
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
                vec3 toEye = uOrtho ? uViewDir : uEye - vPos;
                if (dot(n, toEye) < 0.0) n = -n;
            } else {
                n = normalize(vNormal);
                if (!gl_FrontFacing) n = -n;
                shadow = shadowFactor(n);
            }
            n = bumpedNormal(n);
            color = shade(n, base, shadow, roughness(), metallic());
        }
        color += emission();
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

// ground grid
const char *gridVertexSrc = R"(
in vec3 aPos;
in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
out vec3 vPos;
void main()
{
    vColor = aColor;
    vPos = aPos;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

const char *gridFragmentSrc = R"(
in vec4 vColor;
in vec3 vPos;
uniform vec3 uCenter;
uniform float uRadius;
DECLARE_FRAG_OUTPUT
void main()
{
    float d = length(vPos.xz - uCenter.xz);
    float fade = 1.0 - smoothstep(uRadius * 0.4, uRadius, d);
    FRAG_COLOR = vec4(vColor.rgb, vColor.a * fade);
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
uniform int uPass;              // 0 color, 1 weight (r) and coverage (g)
uniform sampler2D uStrokeTex;   // stroke buffer now, premultiplied, row 0 = top
uniform sampler2D uRefTex;      // stroke buffer before the stroke, same format
uniform sampler2D uDepthTex;    // scene depth seen by the camera
uniform vec3 uEye;
uniform float uNear;
uniform float uFar;
uniform bool uOrtho;
uniform vec3 uViewDir;
DECLARE_FRAG_OUTPUT

float linearDepth(float d)
{
    if (uOrtho) return uNear + d * (uFar - uNear);
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

void main()
{
    float weight = 0.0;
    vec4 p = vec4(0.0);
    if (vClip.w > 0.0) {
        vec3 ndc = vClip.xyz / vClip.w;
        if (abs(ndc.x) <= 1.0 && abs(ndc.y) <= 1.0) {
            vec2 s = ndc.xy * 0.5 + 0.5;
            float sceneDepth = linearDepth(texture(uDepthTex, s).r);
            float fragDepth = linearDepth(ndc.z * 0.5 + 0.5);
            if (fragDepth <= sceneDepth + abs(sceneDepth) * 0.01 + 0.002 * (uFar - uNear) / 100.0) { // not hidden
                vec2 t = vec2(s.x, 1.0 - s.y);
                p = texture(uStrokeTex, t);
                // Only texels the stroke changed are written back, so the
                // rest of the layer never gets resampled.
                vec4 d = abs(p - texture(uRefTex, t));
                float changed = step(0.6 / 255.0, max(max(d.r, d.g), max(d.b, d.a)));
                vec3 v = uOrtho ? uViewDir : normalize(uEye - vPos);
                float facing = smoothstep(0.05, 0.3, abs(dot(normalize(vNormal), v)));
                weight = changed * facing;
            }
        }
    }
    if (uPass == 1) {
        FRAG_COLOR = vec4(weight, 1.0, 0.0, 1.0);
        return;
    }
    vec3 rgb = p.a > 0.0 ? p.rgb / p.a : vec3(0.0);
    FRAG_COLOR = vec4(rgb, p.a);
}
)";

// Layer texture seen through the camera: the starting content of the stroke buffer.
const char *backgroundFragmentSrc = R"(
in vec2 vUV;
uniform sampler2D uTexture;
DECLARE_FRAG_OUTPUT
void main()
{
    FRAG_COLOR = texture(uTexture, vec2(vUV.x, 1.0 - vUV.y));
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
    setMouseTracking(true);                  // brush outline
    setAttribute(Qt::WA_TabletTracking);     // and for a hovering pen

    // Mipmaps of a big texture are costly; rebuild them once painting pauses.
    m_mipmapTimer.setSingleShot(true);
    m_mipmapTimer.setInterval(400);
    connect(&m_mipmapTimer, &QTimer::timeout, this, [this]() {
        if (!m_glReady) return;
        makeCurrent();
        for (const GpuTextureSet &set : std::as_const(m_sets)) {
            for (const GpuTexture &t : set.maps) {
                if (!t.tex) continue;
                glBindTexture(GL_TEXTURE_2D, t.tex);
                glGenerateMipmap(GL_TEXTURE_2D);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            }
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        doneCurrent();
        update();
    });

    m_textureTimer.setSingleShot(true);
    m_textureTimer.setInterval(30);
    connect(&m_textureTimer, SIGNAL(timeout()), SLOT(slotFlushTextureUpdates()));

    // until told otherwise, every mesh shows the whole image
    m_sets.resize(1);
    m_sets[0].maps[ColorMap].source.imageProjection = true;
}

Viewport3DWidget::~Viewport3DWidget()
{
    if (context()) {
        disconnect(context(), nullptr, this, nullptr);
    }
    if (m_glReady) {
        makeCurrent();
        releaseMeshes();
        releaseTextures();
        if (m_layerTex) glDeleteTextures(1, &m_layerTex);
        if (m_shadowTex) glDeleteTextures(1, &m_shadowTex);
        if (m_shadowFbo) glDeleteFramebuffers(1, &m_shadowFbo);
        if (m_gridVbo) glDeleteBuffers(1, &m_gridVbo);
        if (m_gridVao) glDeleteVertexArrays(1, &m_gridVao);
        m_bakeFbo.reset();
        m_backgroundProgram.reset();
        m_gridProgram.reset();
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
    m_selectedMeshes.clear();
    m_meshesDirty = true;
    m_gridDirty = true;
    m_pickCacheValid = false;
    frameAll();
    if (!m_pendingTextureRect.isEmpty() && !m_textureTimer.isActive()) m_textureTimer.start();
    Q_EMIT selectedMeshChanged(-1);
}

void Viewport3DWidget::setViewMode(ViewMode mode)
{
    if (m_viewMode == mode) return;
    m_viewMode = mode;
    m_shadowDirty = true;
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
    setSelectedMeshes(index >= 0 ? QVector<int>{index} : QVector<int>());
}

void Viewport3DWidget::setSelectedMeshes(const QVector<int> &meshes)
{
    QVector<int> valid;
    for (int i : meshes) {
        if (i >= 0 && i < m_model.meshes.size() && !valid.contains(i)) valid.append(i);
    }
    if (valid == m_selectedMeshes) return;
    m_selectedMeshes = valid;
    m_selectedMesh = valid.isEmpty() ? -1 : valid.last();
    m_outlineValid = false;
    update();
    Q_EMIT selectedMeshChanged(m_selectedMesh);
}

void Viewport3DWidget::frameAll()
{
    if (m_projActive) return; // the camera is frozen while a stroke is projected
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
    for (GpuTextureSet &set : m_sets) {
        for (GpuTexture &t : set.maps) t.needsFull = true;
    }

    if (m_image) {
        // the image emits these from its worker threads
        connect(m_image, SIGNAL(sigImageUpdated(QRect)), this, SLOT(slotImageUpdated(QRect)), Qt::QueuedConnection);
        connect(m_image, SIGNAL(sigSizeChanged(QPointF,QPointF)), this, SLOT(slotImageSizeChanged()), Qt::QueuedConnection);
        m_pendingTextureRect = m_image->bounds();
        m_textureTimer.start();
    }
    update();
}

void Viewport3DWidget::setTextureSets(const QVector<TextureSetSources> &sets, const QVector<int> &meshSet)
{
    // Keep the GL textures of sources that didn't change; the rest is
    // uploaded in full on the next flush. Textures without a source are
    // released there too, with the context current.
    const int count = qMax(sets.size(), m_sets.size());
    m_sets.resize(count);
    for (int i = 0; i < count; ++i) {
        for (int m = 0; m < MapCount; ++m) {
            GpuTexture &t = m_sets[i].maps[m];
            const TextureSource src = i < sets.size() ? sets[i].maps[m] : TextureSource();
            if (t.source != src) {
                t.source = src;
                t.needsFull = true;
            }
        }
    }
    m_meshSet = meshSet;
    if (!m_textureTimer.isActive()) m_textureTimer.start();
    update();
}

void Viewport3DWidget::setPaintableMeshes(const QVector<bool> &paintable)
{
    if (m_paintableMeshes == paintable) return;
    m_paintableMeshes = paintable;
    m_outlineValid = false;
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
    if (!m_textureTimer.isActive()) m_textureTimer.start();
}

void Viewport3DWidget::slotImageSizeChanged()
{
    for (GpuTextureSet &set : m_sets) {
        for (GpuTexture &t : set.maps) t.needsFull = true;
    }
    if (m_image) m_pendingTextureRect = m_image->bounds();
    if (!m_textureTimer.isActive()) m_textureTimer.start();
}

void Viewport3DWidget::slotFlushTextureUpdates()
{
    if (!m_glReady || !textureUpdatesWanted()) return; // pending area is kept for later
    makeCurrent();
    uploadTextures(m_pendingTextureRect);
    doneCurrent();
    m_pendingTextureRect = QRect();
    update();
}

void Viewport3DWidget::releaseTextures()
{
    for (GpuTextureSet &set : m_sets) {
        for (GpuTexture &t : set.maps) {
            if (t.tex) glDeleteTextures(1, &t.tex);
            t.tex = 0;
            t.size = QSize();
            t.needsFull = true;
        }
    }
}

void Viewport3DWidget::uploadTextures(const QRect &requested)
{
    const QRect bounds = m_image ? m_image->bounds() : QRect();
    bool uploaded = false;

    for (GpuTextureSet &set : m_sets) {
        for (GpuTexture &t : set.maps) {
            KisPaintDeviceSP device;
            if (m_image && t.source.imageProjection) {
                device = m_image->projection();
            } else if (m_image && t.source.node) {
                KisNodeSP node = t.source.node;
                device = node->projection();
            }
            if (!device || bounds.isEmpty()) {
                if (t.tex) glDeleteTextures(1, &t.tex);
                t.tex = 0;
                t.size = QSize();
                continue;
            }

            QRect rect = requested & bounds;
            if (!t.tex || t.size != bounds.size()) {
                if (!t.tex) glGenTextures(1, &t.tex);
                glBindTexture(GL_TEXTURE_2D, t.tex);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bounds.width(), bounds.height(), 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
                t.size = bounds.size();
                t.needsFull = true;
            }
            if (t.needsFull) {
                rect = bounds;
                t.needsFull = false;
            }
            if (rect.isEmpty()) continue;

            // convertToQImage() with a null profile gives 8 bit sRGB, non-premultiplied
            QImage img = device->convertToQImage(nullptr, rect.x(), rect.y(), rect.width(), rect.height());
            img = img.convertToFormat(QImage::Format_RGBA8888);

            glBindTexture(GL_TEXTURE_2D, t.tex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, rect.x() - bounds.x(), rect.y() - bounds.y(),
                            img.width(), img.height(), GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
            // mipmaps are stale now: sample level 0 until they are rebuilt
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            uploaded = true;
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    if (uploaded) m_mipmapTimer.start();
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
    ok = build(m_backgroundProgram, pickVertexSrc, backgroundFragmentSrc) && ok;

    m_gridProgram.reset(new QOpenGLShaderProgram);
    bool gridOk = m_gridProgram->addShaderFromSourceCode(QOpenGLShader::Vertex, header + gridVertexSrc);
    gridOk = gridOk && m_gridProgram->addShaderFromSourceCode(QOpenGLShader::Fragment, header + gridFragmentSrc);
    m_gridProgram->bindAttributeLocation("aPos", 0);
    m_gridProgram->bindAttributeLocation("aColor", 1);
    gridOk = gridOk && m_gridProgram->link();
    if (!gridOk) {
        warnKrita << "Viewport3D: grid shader build failed:" << m_gridProgram->log();
    }
    ok = ok && gridOk;
    return ok;
}

void Viewport3DWidget::initializeGL()
{
    initializeOpenGLFunctions();
    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [this]() {
        makeCurrent();
        releaseMeshes();
        if (m_projActive) endProjectionStroke();
        releaseTextures();
        if (m_layerTex) glDeleteTextures(1, &m_layerTex);
        if (m_shadowTex) glDeleteTextures(1, &m_shadowTex);
        if (m_shadowFbo) glDeleteFramebuffers(1, &m_shadowFbo);
        if (m_gridVbo) glDeleteBuffers(1, &m_gridVbo);
        if (m_gridVao) glDeleteVertexArrays(1, &m_gridVao);
        m_layerTex = m_shadowTex = m_shadowFbo = m_gridVbo = m_gridVao = 0;
        m_gridDirty = true;
        m_layerTexSize = QSize();
        m_bakeFbo.reset();
        m_shadowDirty = true;
        m_pickCacheValid = false;
        doneCurrent();
        m_glReady = false;
    });

    m_glReady = buildPrograms();
    m_meshesDirty = true;
    m_gridDirty = true;
    for (GpuTextureSet &set : m_sets) {
        for (GpuTexture &t : set.maps) {
            t.tex = 0;
            t.needsFull = true;
        }
    }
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
    if (m_ortho) {
        // same framing as the perspective view at the target distance
        const float halfHeight = m_distance * qTan(qDegreesToRadians(22.5f));
        const float halfWidth = halfHeight * aspect;
        m.ortho(-halfWidth, halfWidth, -halfHeight, halfHeight,
                m_distance - m_sceneRadius * 4.0f, m_distance + m_sceneRadius * 4.0f);
        return m;
    }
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

Viewport3DWidget::CameraState Viewport3DWidget::cameraState() const
{
    CameraState state;
    state.target = m_target;
    state.yaw = m_yaw;
    state.pitch = m_pitch;
    state.distance = m_distance;
    return state;
}

void Viewport3DWidget::setCameraState(const CameraState &state)
{
    if (m_projActive) return;
    m_target = state.target;
    m_yaw = state.yaw;
    m_pitch = qBound(-89.0f, state.pitch, 89.0f);
    m_distance = qBound(m_sceneRadius * 0.05f, state.distance, m_sceneRadius * 50.0f);
    viewChanged();
}

void Viewport3DWidget::viewChanged()
{
    Q_EMIT cameraChanged();
    m_pickCacheValid = false;
    m_shadowDirty = true; // the light follows the camera
    m_outlineValid = false;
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

    glDisable(GL_SCISSOR_TEST);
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
    if (m_viewMode == Lit && (m_shadowDirty || !m_shadowFbo)) {
        // only the camera and mesh visibility move the shadows, not painting
        renderShadowMap(light);
        m_shadowDirty = false;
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
    m_mainProgram->setUniformValue("uTexture", 0);
    m_mainProgram->setUniformValue("uShadowMap", 1);
    m_mainProgram->setUniformValue("uRoughTex", 2);
    m_mainProgram->setUniformValue("uEmitTex", 3);
    m_mainProgram->setUniformValue("uMetalTex", 4);
    m_mainProgram->setUniformValue("uHeightTex", 5);
    m_mainProgram->setUniformValue("uBumpScale", m_sceneRadius * 0.08f * m_bumpStrength);
    m_mainProgram->setUniformValue("uEnvLight", m_envLight);
    m_mainProgram->setUniformValue("uOrtho", m_ortho);
    m_mainProgram->setUniformValue("uViewDir", (eyePosition() - m_target).normalized());

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_viewMode == Lit ? m_shadowTex : 0);

    for (int i = 0; i < m_gpuMeshes.size(); ++i) {
        if (!m_meshVisible[i]) continue;
        const int setIndex = i < m_meshSet.size() ? m_meshSet[i] : 0;
        const GpuTextureSet *set = setIndex >= 0 && setIndex < m_sets.size() ? &m_sets[setIndex] : nullptr;
        const GLuint color = set ? set->maps[ColorMap].tex : 0;
        const GLuint rough = set ? set->maps[RoughnessMap].tex : 0;
        const GLuint emissive = set ? set->maps[EmissionMap].tex : 0;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, color);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, rough);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, emissive);
        const GLuint metal = set ? set->maps[MetallicMap].tex : 0;
        const GLuint height = set ? set->maps[HeightMap].tex : 0;
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, metal);
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, height);
        m_mainProgram->setUniformValue("uHasMetal", metal != 0);
        m_mainProgram->setUniformValue("uHasHeight", height != 0);
        m_mainProgram->setUniformValue("uHasTexture", color != 0);
        m_mainProgram->setUniformValue("uHasRough", rough != 0);
        m_mainProgram->setUniformValue("uHasEmit", emissive != 0);
        m_mainProgram->setUniformValue("uHasUVs", m_model.meshes[i].hasUVs);
        drawMesh(i);
    }
    m_mainProgram->release();

    for (GLenum unit : {GL_TEXTURE5, GL_TEXTURE4, GL_TEXTURE3, GL_TEXTURE2, GL_TEXTURE1, GL_TEXTURE0}) {
        glActiveTexture(unit);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    if (m_gridVisible) drawGrid(viewProj);
    glDisable(GL_DEPTH_TEST);

    paintOverlay();
}

void Viewport3DWidget::drawGrid(const QMatrix4x4 &viewProj)
{
    if (!m_gridProgram || !m_gridProgram->isLinked()) return;

    const QVector3D center = (m_model.boundsMin + m_model.boundsMax) * 0.5f;
    const float radius = qMax(0.0001f, (m_model.boundsMax - m_model.boundsMin).length() * 0.5f);
    const float extent = radius * 3.0f;

    if (m_gridDirty || !m_gridVbo) {
        // a round step near a fifth of the model's size: 0.1, 0.2, 0.5, 1, 2, 5, ...
        const float raw = radius / 5.0f;
        const float magnitude = qPow(10.0f, qFloor(std::log10(raw)));
        float step = magnitude;
        for (float f : {1.0f, 2.0f, 5.0f, 10.0f}) {
            if (magnitude * f >= raw) { step = magnitude * f; break; }
        }
        const float y = m_model.boundsMin.y();
        const int lines = qMin(200, int(extent / step) + 1);
        const float cx = qRound(center.x() / step) * step;
        const float cz = qRound(center.z() / step) * step;

        QVector<float> v;
        auto add = [&v](const QVector3D &p, const QVector4D &c) {
            v << p.x() << p.y() << p.z() << c.x() << c.y() << c.z() << c.w();
        };
        const QVector4D minor(0.55f, 0.55f, 0.55f, 0.35f);
        const QVector4D major(0.65f, 0.65f, 0.65f, 0.55f);
        for (int i = -lines; i <= lines; ++i) {
            const float x = cx + i * step;
            const float z = cz + i * step;
            const bool xAxis = qAbs(z) < step * 0.01f; // line along X through the origin
            const bool zAxis = qAbs(x) < step * 0.01f;
            const QVector4D cz4 = zAxis ? QVector4D(0.25f, 0.45f, 0.95f, 0.8f) : (i % 5 == 0 ? major : minor);
            const QVector4D cx4 = xAxis ? QVector4D(0.95f, 0.3f, 0.3f, 0.8f) : (i % 5 == 0 ? major : minor);
            add(QVector3D(x, y, cz - lines * step), cz4);
            add(QVector3D(x, y, cz + lines * step), cz4);
            add(QVector3D(cx - lines * step, y, z), cx4);
            add(QVector3D(cx + lines * step, y, z), cx4);
        }
        if (!m_gridVao) glGenVertexArrays(1, &m_gridVao);
        if (!m_gridVbo) glGenBuffers(1, &m_gridVbo);
        glBindVertexArray(m_gridVao);
        glBindBuffer(GL_ARRAY_BUFFER, m_gridVbo);
        glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.constData(), GL_STATIC_DRAW);
        const int stride = 7 * sizeof(float);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);
        m_gridVertexCount = v.size() / 7;
        m_gridDirty = false;
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    m_gridProgram->bind();
    m_gridProgram->setUniformValue("uViewProj", viewProj);
    m_gridProgram->setUniformValue("uCenter", center);
    m_gridProgram->setUniformValue("uRadius", extent);
    glBindVertexArray(m_gridVao);
    glDrawArrays(GL_LINES, 0, m_gridVertexCount);
    glBindVertexArray(0);
    m_gridProgram->release();
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Viewport3DWidget::setPaintTargetHint(const QString &hint)
{
    if (m_paintTargetHint == hint) return;
    m_paintTargetHint = hint;
    update();
}

void Viewport3DWidget::setOrthographic(bool ortho)
{
    if (m_ortho == ortho || m_projActive) return;
    m_ortho = ortho;
    viewChanged();
    Q_EMIT orthographicChanged(ortho);
}

void Viewport3DWidget::setBumpStrength(float strength)
{
    m_bumpStrength = qBound(0.0f, strength, 1.0f);
    update();
}

void Viewport3DWidget::setEnvironmentLight(bool on)
{
    if (m_envLight == on) return;
    m_envLight = on;
    update();
}

void Viewport3DWidget::setGridVisible(bool on)
{
    if (m_gridVisible == on) return;
    m_gridVisible = on;
    update();
}

void Viewport3DWidget::setSymmetryX(bool on)
{
    if (m_symmetryX == on) return;
    m_symmetryX = on;
    m_pickCacheValid = false;
    update();
}

QMatrix4x4 Viewport3DWidget::mirrorMatrix() const
{
    // mirror across the plane x = center of the model
    const float cx = (m_model.boundsMin.x() + m_model.boundsMax.x()) * 0.5f;
    QMatrix4x4 m;
    m.translate(cx, 0, 0);
    m.scale(-1, 1, 1);
    m.translate(-cx, 0, 0);
    return m;
}

void Viewport3DWidget::paintOverlay()
{
    QPainter gc(this);
    gc.setRenderHint(QPainter::Antialiasing, true);

    // which mesh strokes land on
    if (m_paintingEnabled) {
        const QString name = paintTargetName();
        QString text;
        if (!name.isEmpty()) {
            text = m_paintTargetHint.isEmpty() ? i18n("Painting on: %1", name)
                                               : i18n("Painting on: %1 (%2)", name, m_paintTargetHint);
        } else {
            text = m_paintTargetHint.isEmpty() ? i18n("Painting on: all visible meshes")
                                               : i18n("Painting on: %1", m_paintTargetHint);
        }
        if (m_symmetryX && m_strokeController && m_strokeController->mode() == Viewport3DStrokeController::UVSpace) {
            text += i18n(" | Mirror X");
        }
        QFont font = gc.font();
        font.setPointSizeF(qMax(7.0, font.pointSizeF() * 0.9));
        gc.setFont(font);
        const QRect box = gc.fontMetrics().boundingRect(text).adjusted(-6, -3, 6, 3);
        const QRect r(QPoint(8, 8), box.size());
        gc.setPen(Qt::NoPen);
        gc.setBrush(QColor(0, 0, 0, 120));
        gc.drawRoundedRect(r, 3, 3);
        gc.setPen(QColor(235, 235, 235));
        gc.drawText(r, Qt::AlignCenter, text);
    }

    if (m_ortho) {
        QFont font = gc.font();
        font.setPointSizeF(qMax(7.0, font.pointSizeF() * 0.85));
        gc.setFont(font);
        gc.setPen(QColor(220, 220, 220, 180));
        gc.drawText(rect().adjusted(8, 0, 0, -6), Qt::AlignLeft | Qt::AlignBottom, i18n("Orthographic"));
    }

    // brush outline at the cursor
    const bool navigating = m_drag != Drag::None && m_drag != Drag::Paint;
    if (m_paintingEnabled && m_strokeController && !navigating && !m_spaceHeld
            && rect().contains(m_hoverPos.toPoint())) {
        if (!m_outlineValid) {
            // needs the pick buffers, which can't be rendered in the middle of a paint
            QTimer::singleShot(0, this, [this]() { updateBrushOutline(); update(); });
        }
        const qreal diameter = m_outlineDiameter;
        if (m_outlineValid && diameter > 1.0) {
            const QRectF circle(m_hoverPos.x() - diameter / 2, m_hoverPos.y() - diameter / 2, diameter, diameter);
            gc.setBrush(Qt::NoBrush);
            gc.setPen(QPen(QColor(0, 0, 0, 160), 2.5));
            gc.drawEllipse(circle);
            gc.setPen(QPen(QColor(255, 255, 255, 220), 1.0));
            gc.drawEllipse(circle);
        }
    }
}

void Viewport3DWidget::updateBrushOutline()
{
    m_outlineValid = true;
    m_outlineDiameter = 0.0;
    if (!m_strokeController || !m_paintingEnabled || !rect().contains(m_hoverPos.toPoint())) return;
    const qreal dpr = devicePixelRatioF();
    m_outlineDiameter = m_strokeController->brushOutlineDiameter(m_hoverPos * dpr) / dpr;
}

void Viewport3DWidget::resetView()
{
    if (m_projActive) return;
    m_yaw = 35.0f;
    m_pitch = 20.0f;
    frameAll();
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

    QImage *targets[4] = {&m_pickIds, &m_pickUVs, &m_pickMirrorIds, &m_pickMirrorUVs};
    const int passes = m_symmetryX ? 4 : 2;
    for (int pass = 0; pass < passes; ++pass) {
        // passes 2 and 3 draw the model mirrored across X: the surface seen
        // there at a pixel is the mirror of the one seen in passes 0 and 1
        m_pickProgram->setUniformValue("uViewProj", pass < 2 ? viewProj : viewProj * mirrorMatrix());
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        m_pickProgram->setUniformValue("uPass", pass % 2);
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
    if (!m_symmetryX) {
        m_pickMirrorIds = QImage();
        m_pickMirrorUVs = QImage();
    }
    m_pickProgram->release();
    fbo.release();
    glDisable(GL_DEPTH_TEST);
    doneCurrent();

    m_pickCacheValid = true;
}

namespace
{
Viewport3DWidget::PickResult readPick(const QImage &ids, const QImage &uvs, const QPointF &widgetPos, qreal dpr)
{
    Viewport3DWidget::PickResult result;
    const int w = ids.width();
    const int h = ids.height();
    if (w <= 0 || h <= 0 || uvs.size() != ids.size()) return result;
    const int px = qBound(0, int(widgetPos.x() * dpr), w - 1);
    const int py = qBound(0, h - 1 - int(widgetPos.y() * dpr), h - 1);

    const uchar *id = ids.constScanLine(py) + px * 4;
    const uchar *uv = uvs.constScanLine(py) + px * 4;
    const int meshId = id[0] * 256 + id[1];
    if (meshId > 0) {
        result.mesh = meshId - 1;
        result.u = (uv[0] * 256 + uv[1]) / 65535.0f;
        result.v = (uv[2] * 256 + uv[3]) / 65535.0f;
    }
    return result;
}
} // namespace

Viewport3DWidget::PickResult Viewport3DWidget::pick(const QPointF &widgetPos)
{
    if (!m_glReady || m_model.isEmpty() || !QRectF(rect()).contains(widgetPos)) return PickResult();
    if (!m_pickCacheValid) renderPickCache();
    return readPick(m_pickIds, m_pickUVs, widgetPos, devicePixelRatioF());
}

Viewport3DWidget::PickResult Viewport3DWidget::mirrorPick(const QPointF &widgetPos)
{
    if (!m_symmetryX || !m_glReady || m_model.isEmpty() || !QRectF(rect()).contains(widgetPos)) return PickResult();
    if (!m_pickCacheValid) renderPickCache();
    return readPick(m_pickMirrorIds, m_pickMirrorUVs, widgetPos, devicePixelRatioF());
}

bool Viewport3DWidget::mirrorImagePosition(const QPointF &pos, QPointF *imagePos)
{
    const PickResult p = mirrorPick(pos);
    return isMeshPaintable(p.mesh) && imagePosition(p, imagePos);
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

bool Viewport3DWidget::isMeshPaintable(int index) const
{
    if (index < 0 || index >= m_model.meshes.size() || !isMeshVisible(index) || !m_model.meshes[index].hasUVs) {
        return false;
    }
    if (index < m_paintableMeshes.size() && !m_paintableMeshes[index]) return false;
    return m_selectedMeshes.isEmpty() || m_selectedMeshes.contains(index);
}

QString Viewport3DWidget::paintTargetName() const
{
    if (m_selectedMeshes.size() > 1) {
        return i18np("1 selected mesh", "%1 selected meshes", m_selectedMeshes.size());
    }
    if (m_selectedMesh >= 0 && m_selectedMesh < m_model.meshes.size()) {
        return m_model.meshes[m_selectedMesh].name;
    }
    return QString();
}

qreal Viewport3DWidget::devicePixelsPerTexel(const QPointF &devicePos)
{
    if (!m_glReady || m_model.isEmpty() || !m_image) return 0.0;
    if (!m_pickCacheValid) renderPickCache();

    const int w = m_pickIds.width();
    const int h = m_pickIds.height();
    const QRect b = m_image->bounds();

    auto sample = [&](int x, int y, int *mesh, QPointF *texel) {
        if (x < 0 || y < 0 || x >= w || y >= h) return false;
        const int py = h - 1 - y;
        const uchar *id = m_pickIds.constScanLine(py) + x * 4;
        const uchar *uv = m_pickUVs.constScanLine(py) + x * 4;
        *mesh = id[0] * 256 + id[1] - 1;
        if (*mesh < 0) return false;
        *texel = QPointF((uv[0] * 256 + uv[1]) / 65535.0 * b.width(),
                         (uv[2] * 256 + uv[3]) / 65535.0 * b.height());
        return true;
    };

    const int cx = qRound(devicePos.x());
    const int cy = qRound(devicePos.y());
    int mesh = -1;
    QPointF center;
    if (!sample(cx, cy, &mesh, &center)) return 0.0;

    // texels covered by a few screen pixels around the point, in x and y
    qreal total = 0.0;
    int count = 0;
    const int step = 3;
    const QPoint dirs[4] = {QPoint(step, 0), QPoint(-step, 0), QPoint(0, step), QPoint(0, -step)};
    for (const QPoint &d : dirs) {
        int m = -1;
        QPointF t;
        if (!sample(cx + d.x(), cy + d.y(), &m, &t) || m != mesh) continue;
        const qreal len = QLineF(center, t).length();
        if (len <= 0.0 || len > 0.25 * qMax(b.width(), b.height())) continue; // seam
        total += len / step;
        ++count;
    }
    if (!count || total <= 0.0) return 0.0;
    return count / total; // screen pixels per texel
}

QSize Viewport3DWidget::strokeBufferSize() const
{
    const qreal dpr = devicePixelRatioF();
    return QSize(qMax(1, int(width() * dpr)), qMax(1, int(height() * dpr)));
}

void Viewport3DWidget::updateLayerTexture(const QImage &image, const QPoint &offset, const QSize &size)
{
    if (!m_glReady || size.isEmpty()) return;
    makeCurrent();
    if (!m_layerTex || m_layerTexSize != size) {
        if (!m_layerTex) glGenTextures(1, &m_layerTex);
        glBindTexture(GL_TEXTURE_2D, m_layerTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size.width(), size.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        // nearest when magnified, so texels come back unchanged after the round trip
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        m_layerTexSize = size;
    }
    if (!image.isNull()) {
        const QImage img = image.convertToFormat(QImage::Format_RGBA8888);
        glBindTexture(GL_TEXTURE_2D, m_layerTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, offset.x(), offset.y(), img.width(), img.height(),
                        GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    doneCurrent();
}

namespace
{
GLuint createScreenTexture(QOpenGLExtraFunctions *f, const QSize &size, const void *pixels)
{
    GLuint tex = 0;
    f->glGenTextures(1, &tex);
    f->glBindTexture(GL_TEXTURE_2D, tex);
    f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    f->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size.width(), size.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f->glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}
} // namespace

bool Viewport3DWidget::beginProjectionStroke(QImage *background)
{
    if (!m_glReady || m_model.isEmpty() || !m_layerTex) return false;
    endProjectionStroke();

    bool anyPaintable = false;
    for (int i = 0; i < m_model.meshes.size(); ++i) anyPaintable |= isMeshPaintable(i);
    if (!anyPaintable) return false;

    // the pick buffers tell which texels a screen area covers
    if (!m_pickCacheValid) renderPickCache();

    makeCurrent();
    if (m_meshesDirty) uploadMeshes();

    m_strokeSize = strokeBufferSize();
    m_strokeViewProj = projectionMatrix() * viewMatrix();
    m_strokeEye = eyePosition();
    m_strokeOrtho = m_ortho;
    m_strokeViewDir = (eyePosition() - m_target).normalized();
    if (m_ortho) {
        m_strokeNear = m_distance - m_sceneRadius * 4.0f;
        m_strokeFar = m_distance + m_sceneRadius * 4.0f;
    } else {
        m_strokeNear = qMax(m_distance - m_sceneRadius * 2.0f, m_distance * 0.01f);
        m_strokeFar = m_distance + m_sceneRadius * 4.0f;
    }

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
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());

    // The active layer as the camera sees it, on the meshes that can be
    // painted. Other meshes only occlude. The brush paints over this, so
    // blending modes and color mixing see the real layer content.
    if (background) {
        QOpenGLFramebufferObject fbo(m_strokeSize, QOpenGLFramebufferObject::Depth);
        fbo.bind();
        glViewport(0, 0, m_strokeSize.width(), m_strokeSize.height());
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);

        m_depthProgram->bind();
        m_depthProgram->setUniformValue("uLightMatrix", m_strokeViewProj);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        for (int i = 0; i < m_gpuMeshes.size(); ++i) {
            if (m_meshVisible[i] && !isMeshPaintable(i)) drawMesh(i);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        m_depthProgram->release();

        m_backgroundProgram->bind();
        m_backgroundProgram->setUniformValue("uViewProj", m_strokeViewProj);
        m_backgroundProgram->setUniformValue("uTexture", 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_layerTex);
        for (int i = 0; i < m_gpuMeshes.size(); ++i) {
            if (isMeshPaintable(i)) drawMesh(i);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        m_backgroundProgram->release();

        QImage img(m_strokeSize, QImage::Format_RGBA8888);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, m_strokeSize.width(), m_strokeSize.height(), GL_RGBA, GL_UNSIGNED_BYTE, img.bits());
        fbo.release();
        *background = img.mirrored(false, true); // GL rows are bottom-up
    }
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());

    // reference and live buffer start out the same (transparent until set)
    m_strokeTex = createScreenTexture(this, m_strokeSize, nullptr);
    m_refTex = createScreenTexture(this, m_strokeSize, nullptr);
    doneCurrent();

    m_projActive = true;
    return true;
}

void Viewport3DWidget::setProjectionReference(const QImage &image)
{
    if (!m_projActive || image.size() != m_strokeSize) return;
    const QImage img = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    makeCurrent();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (GLuint tex : {m_refTex, m_strokeTex}) {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.width(), img.height(), GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    doneCurrent();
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
}

QRect Viewport3DWidget::textureRectForScreenRect(const QRect &screenRect, const QSize &textureSize) const
{
    const int w = m_pickIds.width();
    const int h = m_pickIds.height();
    const QRect r = screenRect & QRect(0, 0, w, h);
    if (r.isEmpty() || !m_pickCacheValid) return QRect();

    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const int py = h - 1 - y;
        const uchar *ids = m_pickIds.constScanLine(py);
        const uchar *uvs = m_pickUVs.constScanLine(py);
        for (int x = r.left(); x <= r.right(); ++x) {
            const int mesh = ids[x * 4] * 256 + ids[x * 4 + 1] - 1;
            if (!isMeshPaintable(mesh)) continue;
            const uchar *uv = uvs + x * 4;
            const int tx = int((uv[0] * 256 + uv[1]) / 65535.0 * textureSize.width());
            const int ty = int((1.0 - (uv[2] * 256 + uv[3]) / 65535.0) * textureSize.height());
            x0 = qMin(x0, tx); x1 = qMax(x1, tx);
            y0 = qMin(y0, ty); y1 = qMax(y1, ty);
        }
    }
    if (x1 < x0) return QRect();

    // screen samples can skip texels between them when zoomed out
    const qreal spread = qMax(qreal(x1 - x0 + 1) / r.width(), qreal(y1 - y0 + 1) / r.height());
    const int margin = 2 + int(qCeil(spread * 2.0));
    return QRect(QPoint(x0, y0), QPoint(x1, y1)).adjusted(-margin, -margin, margin, margin)
            & QRect(QPoint(), textureSize);
}

namespace
{
// Grows written texels into texels no triangle covers, so that bilinear
// filtering and mipmaps don't pull old color in at UV seams.
// @p color is straight RGBA, @p weight has the write weight in r and the
// UV coverage in g.
void padAcrossSeams(QImage &color, QImage &weight, int iterations)
{
    const int w = color.width();
    const int h = color.height();

    for (int it = 0; it < iterations; ++it) {
        const QImage srcColor = color.copy();
        const QImage srcWeight = weight.copy();
        for (int y = 0; y < h; ++y) {
            uchar *wRow = weight.scanLine(y);
            uchar *cRow = color.scanLine(y);
            for (int x = 0; x < w; ++x) {
                if (wRow[x * 4 + 1] || wRow[x * 4]) continue; // covered or already written
                int bestX = -1, bestY = -1;
                int bestWeight = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = y + dy;
                    if (yy < 0 || yy >= h) continue;
                    const uchar *row = srcWeight.constScanLine(yy);
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx;
                        if (xx < 0 || xx >= w) continue;
                        if (row[xx * 4] > bestWeight) {
                            bestWeight = row[xx * 4];
                            bestX = xx;
                            bestY = yy;
                        }
                    }
                }
                if (bestX >= 0) {
                    memcpy(cRow + x * 4, srcColor.constScanLine(bestY) + bestX * 4, 4);
                    wRow[x * 4] = uchar(bestWeight);
                }
            }
        }
    }
}
} // namespace

bool Viewport3DWidget::bakeProjection(const QRect &screenRect, const QSize &textureSize,
                                      QImage *color, QImage *weight, QRect *textureRect)
{
    *textureRect = QRect();
    if (!m_projActive || textureSize.isEmpty()) return false;

    const int padding = 4;
    const QRect texRect = textureRectForScreenRect(screenRect, textureSize);
    if (texRect.isEmpty()) return false;
    const QRect readRect = texRect.adjusted(-padding, -padding, padding, padding) & QRect(QPoint(), textureSize);

    makeCurrent();
    if (!m_bakeFbo || m_bakeFbo->size() != textureSize) {
        GLint maxSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
        if (textureSize.width() > maxSize || textureSize.height() > maxSize) {
            warnKrita << "Viewport3D: texture too large to bake on this GPU:" << textureSize << "max" << maxSize;
            doneCurrent();
            return false;
        }
        m_bakeFbo.reset(new QOpenGLFramebufferObject(textureSize, QOpenGLFramebufferObject::NoAttachment,
                                                     GL_TEXTURE_2D, GL_RGBA8));
    }

    m_bakeFbo->bind();
    glViewport(0, 0, textureSize.width(), textureSize.height());
    // GL rows are bottom-up (v = 0 first), image rows are top-down
    const QRect glRect(readRect.x(), textureSize.height() - readRect.y() - readRect.height(),
                       readRect.width(), readRect.height());
    glEnable(GL_SCISSOR_TEST);
    glScissor(glRect.x(), glRect.y(), glRect.width(), glRect.height());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    m_bakeProgram->bind();
    m_bakeProgram->setUniformValue("uViewProj", m_strokeViewProj);
    m_bakeProgram->setUniformValue("uEye", m_strokeEye);
    m_bakeProgram->setUniformValue("uNear", m_strokeNear);
    m_bakeProgram->setUniformValue("uFar", m_strokeFar);
    m_bakeProgram->setUniformValue("uOrtho", m_strokeOrtho);
    m_bakeProgram->setUniformValue("uViewDir", m_strokeViewDir);
    m_bakeProgram->setUniformValue("uStrokeTex", 0);
    m_bakeProgram->setUniformValue("uDepthTex", 1);
    m_bakeProgram->setUniformValue("uRefTex", 2);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_strokeTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_strokeDepthTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, m_refTex);

    QImage result[2];
    for (int pass = 0; pass < 2; ++pass) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        m_bakeProgram->setUniformValue("uPass", pass);
        for (int i = 0; i < m_gpuMeshes.size(); ++i) {
            if (isMeshPaintable(i)) drawMesh(i);
        }
        result[pass] = QImage(readRect.size(), QImage::Format_RGBA8888);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(glRect.x(), glRect.y(), glRect.width(), glRect.height(), GL_RGBA, GL_UNSIGNED_BYTE,
                     result[pass].bits());
    }

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    m_bakeProgram->release();
    glDisable(GL_SCISSOR_TEST);
    m_bakeFbo->release();
    doneCurrent();

    *color = result[0].mirrored(false, true);
    *weight = result[1].mirrored(false, true);
    padAcrossSeams(*color, *weight, padding);
    *textureRect = readRect;
    return true;
}

void Viewport3DWidget::endProjectionStroke()
{
    if (!m_projActive && !m_strokeTex) return;
    if (m_glReady) {
        makeCurrent();
        if (m_strokeTex) glDeleteTextures(1, &m_strokeTex);
        if (m_refTex) glDeleteTextures(1, &m_refTex);
        if (m_strokeDepthTex) glDeleteTextures(1, &m_strokeDepthTex);
        if (m_strokeDepthFbo) glDeleteFramebuffers(1, &m_strokeDepthFbo);
        m_bakeFbo.reset();
        doneCurrent();
    }
    m_strokeTex = m_refTex = m_strokeDepthTex = m_strokeDepthFbo = 0;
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
    update();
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

bool Viewport3DWidget::paintablePosition(const QPointF &pos, QPointF *imagePos)
{
    const PickResult p = pick(pos);
    return isMeshPaintable(p.mesh) && imagePosition(p, imagePos);
}

bool Viewport3DWidget::startStrokeAt(const QPointF &pos, QEvent *event)
{
    if (m_strokeController->mode() == Viewport3DStrokeController::Projection) {
        if (m_strokeController->isFinishing()) return false; // starts on a later move
        const QPointF screen = pos * devicePixelRatioF();
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, screen));
        return m_strokeController->beginProjection(ev.data(), screen);
    }

    QPointF imagePos;
    if (!paintablePosition(pos, &imagePos)) return false;
    QPointF mirrorPos;
    const bool mirrored = m_symmetryX && mirrorImagePosition(pos, &mirrorPos);
    QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, imagePos));
    if (!m_strokeController->begin(ev.data(), imagePos, m_symmetryX, mirrored ? &mirrorPos : nullptr)) return false;
    m_lastStrokeImagePos = imagePos;
    return true;
}

bool Viewport3DWidget::paintPress(const QPointF &pos, QEvent *event)
{
    if (!m_strokeController || !m_paintingEnabled || m_model.isEmpty()) return false;
    if (!m_strokeController->canPaint()) return false; // says why, falls back to navigation

    m_strokeOnSurface = startStrokeAt(pos, event);
    // Pressing on empty space, or while the previous stroke is still being
    // applied, still starts a stroke gesture: painting begins on a later move.
    return true;
}

void Viewport3DWidget::paintMove(const QPointF &pos, QEvent *event)
{
    if (m_strokeController->mode() == Viewport3DStrokeController::Projection) {
        if (!m_strokeOnSurface) {
            m_strokeOnSurface = startStrokeAt(pos, event);
            return;
        }
        const QPointF screen = pos * devicePixelRatioF();
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, screen));
        m_strokeController->move(ev.data(), screen);
        return;
    }

    QPointF imagePos;
    if (!paintablePosition(pos, &imagePos)) {
        // left the model: lift the brush
        if (m_strokeOnSurface) {
            m_strokeController->end();
            m_strokeOnSurface = false;
        }
        return;
    }

    // Crossing a UV seam jumps across the texture. Restart the stroke there
    // instead of drawing a line through unrelated texture islands.
    const QRect b = m_image->bounds();
    const qreal seamJump = qMax<qreal>(32.0, 0.06 * qMax(b.width(), b.height()));
    const bool jumped = m_strokeOnSurface && QLineF(m_lastStrokeImagePos, imagePos).length() > seamJump;

    if (!m_strokeOnSurface || jumped) {
        if (jumped) m_strokeController->end();
        m_strokeOnSurface = startStrokeAt(pos, event);
    } else {
        QPointF mirrorPos;
        const bool mirrored = m_symmetryX && mirrorImagePosition(pos, &mirrorPos);
        QScopedPointer<KoPointerEvent> ev(makePointerEvent(event, imagePos));
        m_strokeController->move(ev.data(), imagePos, mirrored ? &mirrorPos : nullptr);
        m_lastStrokeImagePos = imagePos;
    }
}

void Viewport3DWidget::paintRelease()
{
    if (m_strokeOnSurface && m_strokeController) {
        m_strokeController->end();
    }
    m_strokeOnSurface = false;
}

// ---------------------------------------------------------------------------
// Input. Mouse and pen share the same handlers.
//   Left drag / pen: paint (orbit when painting is off)
//   Space + drag: orbit, Shift+Space + drag: pan, Ctrl+Space + drag: zoom
//   Middle drag or Alt+left drag: orbit, Right drag, Shift+middle or Alt+middle: pan,
//   Alt+right drag: zoom, wheel: zoom
//   Ctrl+click: select mesh (Ctrl+click on empty space: paint all meshes)
//   F: frame, Home: reset view, numpad 1/3/7 (+Ctrl): front/right/top (back/left/bottom),
//   numpad 5: perspective / orthographic,
//   arrows: orbit in steps, +/-: zoom
// ---------------------------------------------------------------------------

void Viewport3DWidget::pointerPress(const QPointF &pos, Qt::MouseButton button, Qt::KeyboardModifiers mods, QEvent *event)
{
    m_lastPointerPos = pos;
    m_pressPos = pos;
    const bool alt = mods & Qt::AltModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool ctrl = mods & Qt::ControlModifier;
    m_pressShift = shift;

    if (m_spaceHeld) {
        m_drag = ctrl ? Drag::Zoom : shift ? Drag::Pan : Drag::Orbit;
    } else if (alt) {
        m_drag = button == Qt::RightButton ? Drag::Zoom : button == Qt::MiddleButton ? Drag::Pan : Drag::Orbit;
    } else if (button == Qt::MiddleButton) {
        m_drag = shift ? Drag::Pan : Drag::Orbit;
    } else if (button == Qt::RightButton) {
        m_drag = Drag::Pan;
    } else if (button == Qt::LeftButton) {
        if (!ctrl && paintPress(pos, event)) {
            m_drag = Drag::Paint;
        } else {
            m_drag = Drag::Click;
        }
    }
    update(); // hides the brush outline while navigating
}

void Viewport3DWidget::pointerMove(const QPointF &pos, QEvent *event)
{
    const QPointF delta = pos - m_lastPointerPos;
    m_lastPointerPos = pos;
    m_hoverPos = pos;
    m_outlineValid = false;

    if (m_drag == Drag::Paint) {
        paintMove(pos, event);
        update();
        return;
    }

    if (m_drag == Drag::Click && (pos - m_pressPos).manhattanLength() > 4) {
        // left drag that is not painting orbits
        m_drag = Drag::Orbit;
    }

    switch (m_drag) {
    case Drag::Orbit:
        orbit(-delta.x() * 0.4f, delta.y() * 0.4f);
        break;
    case Drag::Pan: {
        const QMatrix4x4 inv = viewMatrix().inverted();
        const QVector3D right = inv.mapVector(QVector3D(1, 0, 0));
        const QVector3D up = inv.mapVector(QVector3D(0, 1, 0));
        const float scale = 2.0f * m_distance * qTan(qDegreesToRadians(22.5f)) / qMax(1, height());
        m_target += (float(-delta.x()) * right + float(delta.y()) * up) * scale;
        viewChanged();
        break;
    }
    case Drag::Zoom:
        zoom(float(qPow(1.008, delta.y() - delta.x())));
        break;
    case Drag::None:
        if (m_paintingEnabled) update(); // brush outline follows the cursor
        break;
    default:
        break;
    }
}

void Viewport3DWidget::pointerRelease(const QPointF &pos, Qt::MouseButton button)
{
    if (m_drag == Drag::Paint) {
        paintRelease();
    } else if (m_drag == Drag::Click && button == Qt::LeftButton) {
        const int mesh = pick(pos).mesh;
        if (m_pressShift && mesh >= 0) {
            // Ctrl+Shift+click adds or removes a mesh
            QVector<int> meshes = m_selectedMeshes;
            if (meshes.contains(mesh)) meshes.removeAll(mesh); else meshes.append(mesh);
            setSelectedMeshes(meshes);
        } else {
            setSelectedMesh(mesh);
        }
    }
    m_drag = Drag::None;
    update();
}

void Viewport3DWidget::orbit(float yawDelta, float pitchDelta)
{
    if (m_projActive) return; // the camera is frozen while a stroke is projected
    m_yaw += yawDelta;
    m_pitch = qBound(-89.0f, m_pitch + pitchDelta, 89.0f);
    viewChanged();
}

void Viewport3DWidget::zoom(float factor)
{
    if (m_projActive) return;
    m_distance = qBound(m_sceneRadius * 0.05f, m_distance * factor, m_sceneRadius * 50.0f);
    viewChanged();
}

void Viewport3DWidget::setView(float yaw, float pitch)
{
    if (m_projActive) return;
    m_yaw = yaw;
    m_pitch = pitch;
    viewChanged();
}

bool Viewport3DWidget::ignoreMouseEvent(QMouseEvent *event) const
{
    // A pen sends tablet events and, depending on the driver, mouse events
    // for the same contact too. Those must not start a second gesture.
    if (m_tabletDown) return true;
    return event->source() != Qt::MouseEventNotSynthesized && m_tabletReleaseTimer.isValid()
            && m_tabletReleaseTimer.elapsed() < 150 && event->type() != QEvent::MouseMove;
}

void Viewport3DWidget::mousePressEvent(QMouseEvent *event)
{
    event->accept();
    if (ignoreMouseEvent(event) || m_drag != Drag::None) return;
    pointerPress(event->localPos(), event->button(), event->modifiers(), event);
}

void Viewport3DWidget::mouseMoveEvent(QMouseEvent *event)
{
    event->accept();
    if (ignoreMouseEvent(event)) return;
    pointerMove(event->localPos(), event);
}

void Viewport3DWidget::mouseReleaseEvent(QMouseEvent *event)
{
    event->accept();
    if (ignoreMouseEvent(event) || m_drag == Drag::None) return;
    pointerRelease(event->localPos(), event->button());
}

void Viewport3DWidget::tabletEvent(QTabletEvent *event)
{
    event->accept();
    switch (event->type()) {
    case QEvent::TabletPress:
        if (m_tabletDown) return;
        m_tabletDown = true;
        if (m_drag == Drag::Paint) {
            // the driver sent a mouse press first: keep that stroke, the pen
            // takes over from here (with pressure)
            return;
        }
        if (m_drag == Drag::None) {
            pointerPress(event->posF(), event->button(), event->modifiers(), event);
        }
        return;
    case QEvent::TabletMove:
        if (m_tabletDown) {
            pointerMove(event->posF(), event);
        } else {
            m_hoverPos = event->posF(); // hovering pen
            m_outlineValid = false;
            if (m_paintingEnabled) update();
        }
        return;
    case QEvent::TabletRelease:
        if (!m_tabletDown) return;
        m_tabletDown = false;
        m_tabletReleaseTimer.start();
        pointerRelease(event->posF(), event->button());
        return;
    default:
        event->ignore();
        break;
    }
}

void Viewport3DWidget::wheelEvent(QWheelEvent *event)
{
    event->accept();
    const float steps = event->angleDelta().y() / 120.0f;
    zoom(float(qPow(0.85f, steps)));
}

bool Viewport3DWidget::handlesKey(QKeyEvent *event) const
{
    switch (event->key()) {
    case Qt::Key_Space:
    case Qt::Key_F:
    case Qt::Key_Home:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Plus:
    case Qt::Key_Minus:
    case Qt::Key_Equal:
        return true;
    case Qt::Key_1:
    case Qt::Key_3:
    case Qt::Key_5:
    case Qt::Key_7:
        return event->modifiers() & Qt::KeypadModifier;
    default:
        return false;
    }
}

bool Viewport3DWidget::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        // keep Krita's own shortcuts from taking the viewport's keys
        QKeyEvent *key = static_cast<QKeyEvent*>(event);
        if (handlesKey(key)) {
            event->accept();
            return true;
        }
    }
    return QOpenGLWidget::event(event);
}

void Viewport3DWidget::enterEvent(QEvent *event)
{
    QOpenGLWidget::enterEvent(event);
    // keyboard navigation works while hovering, like on the 2D canvas
    if (window()->isActiveWindow()) setFocus(Qt::MouseFocusReason);
}

void Viewport3DWidget::leaveEvent(QEvent *event)
{
    QOpenGLWidget::leaveEvent(event);
    m_hoverPos = QPointF(-1, -1);
    update();
}

void Viewport3DWidget::keyPressEvent(QKeyEvent *event)
{
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    if (!handlesKey(event)) {
        QOpenGLWidget::keyPressEvent(event);
        return;
    }
    switch (event->key()) {
    case Qt::Key_Space:
        if (!event->isAutoRepeat()) {
            m_spaceHeld = true;
            setCursor(Qt::SizeAllCursor);
        }
        break;
    case Qt::Key_F:
        frameAll();
        break;
    case Qt::Key_Home:
        resetView();
        break;
    case Qt::Key_Left:  orbit(15.0f, 0.0f); break;
    case Qt::Key_Right: orbit(-15.0f, 0.0f); break;
    case Qt::Key_Up:    orbit(0.0f, 15.0f); break;
    case Qt::Key_Down:  orbit(0.0f, -15.0f); break;
    case Qt::Key_Plus:
    case Qt::Key_Equal: zoom(0.85f); break;
    case Qt::Key_Minus: zoom(1.0f / 0.85f); break;
    case Qt::Key_1: setView(ctrl ? 180.0f : 0.0f, 0.0f); break;   // front / back
    case Qt::Key_3: setView(ctrl ? -90.0f : 90.0f, 0.0f); break;  // right / left
    case Qt::Key_7: setView(m_yaw, ctrl ? -89.0f : 89.0f); break; // top / bottom
    case Qt::Key_5: setOrthographic(!m_ortho); break;
    default:
        QOpenGLWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

void Viewport3DWidget::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = false;
        setCursor(m_paintingEnabled ? Qt::CrossCursor : Qt::ArrowCursor);
        event->accept();
        return;
    }
    QOpenGLWidget::keyReleaseEvent(event);
}

void Viewport3DWidget::focusOutEvent(QFocusEvent *event)
{
    QOpenGLWidget::focusOutEvent(event);
    if (m_spaceHeld) {
        m_spaceHeld = false;
        setCursor(m_paintingEnabled ? Qt::CrossCursor : Qt::ArrowCursor);
    }
}
