/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DDocumentState.h"

#include <QDataStream>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <kis_annotation.h>
#include <kis_image.h>

namespace
{
const QString ModelAnnotation = QStringLiteral("krita3d_model");
const QString ViewAnnotation = QStringLiteral("krita3d_view");
const quint32 ModelMagic = 0x4b33444d; // "K3DM"
const quint32 ModelVersion = 2; // 2: meshes carry their material name
}

namespace Viewport3DDocumentState
{

QByteArray serializeModel(const Viewport3DModel &model)
{
    QByteArray raw;
    {
        QDataStream out(&raw, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_5_12);
        out.setFloatingPointPrecision(QDataStream::SinglePrecision);
        out << ModelMagic << ModelVersion << model.sourcePath << model.boundsMin << model.boundsMax
            << qint32(model.meshes.size());
        for (const Viewport3DMesh &mesh : model.meshes) {
            out << mesh.name << mesh.material << mesh.hasUVs << qint32(mesh.vertexCount) << mesh.boundsMin << mesh.boundsMax
                << qint32(mesh.vertices.size());
            out.writeRawData(reinterpret_cast<const char*>(mesh.vertices.constData()),
                             mesh.vertices.size() * int(sizeof(float)));
        }
    }
    return qCompress(raw, 6);
}

bool deserializeModel(const QByteArray &data, Viewport3DModel *model)
{
    const QByteArray raw = qUncompress(data);
    if (raw.isEmpty()) return false;

    QDataStream in(raw);
    in.setVersion(QDataStream::Qt_5_12);
    in.setFloatingPointPrecision(QDataStream::SinglePrecision);

    quint32 magic = 0, version = 0;
    qint32 meshCount = 0;
    Viewport3DModel result;
    in >> magic >> version;
    if (magic != ModelMagic || version < 1 || version > ModelVersion) return false;
    in >> result.sourcePath >> result.boundsMin >> result.boundsMax >> meshCount;
    if (in.status() != QDataStream::Ok || meshCount < 0 || meshCount > 100000) return false;

    for (int i = 0; i < meshCount; ++i) {
        Viewport3DMesh mesh;
        qint32 vertexCount = 0, floats = 0;
        in >> mesh.name;
        if (version >= 2) in >> mesh.material;
        in >> mesh.hasUVs >> vertexCount >> mesh.boundsMin >> mesh.boundsMax >> floats;
        if (in.status() != QDataStream::Ok || floats < 0
                || floats != vertexCount * Viewport3DMesh::FloatsPerVertex
                || qint64(floats) * qint64(sizeof(float)) > raw.size()) {
            return false;
        }
        mesh.vertexCount = vertexCount;
        mesh.vertices.resize(floats);
        const int bytes = floats * int(sizeof(float));
        if (in.readRawData(reinterpret_cast<char*>(mesh.vertices.data()), bytes) != bytes) return false;
        result.meshes.append(mesh);
    }
    *model = result;
    return true;
}

QByteArray serializeView(const View &view)
{
    QJsonObject o;
    o["version"] = 1;
    o["target"] = QJsonArray{view.target.x(), view.target.y(), view.target.z()};
    o["yaw"] = view.yaw;
    o["pitch"] = view.pitch;
    o["distance"] = view.distance;
    QJsonArray visible;
    for (bool v : view.meshVisible) visible.append(v);
    o["meshVisible"] = visible;
    o["selectedMesh"] = view.selectedMesh;
    o["viewMode"] = view.viewMode;
    o["paintMode"] = view.paintMode;
    o["lockBrushSize"] = view.lockBrushSize;
    o["uvOverlay"] = view.uvOverlay;
    o["activeTextureSet"] = view.activeTextureSet;
    o["activeMap"] = view.activeMap;
    o["activeMapName"] = view.activeMapName;
    QJsonArray sets;
    for (const QString &set : view.meshSets) sets.append(set);
    o["meshSets"] = sets;
    o["bumpStrength"] = view.bumpStrength;
    o["display"] = view.display;
    o["orthographic"] = view.orthographic;
    o["symmetryX"] = view.symmetryX;
    o["environmentLight"] = view.environmentLight;
    o["grid"] = view.grid;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

View deserializeView(const QByteArray &data)
{
    View view;
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isObject()) return view;
    const QJsonObject o = doc.object();
    const QJsonArray t = o["target"].toArray();
    if (t.size() == 3) {
        view.target = QVector3D(float(t[0].toDouble()), float(t[1].toDouble()), float(t[2].toDouble()));
    }
    view.yaw = float(o["yaw"].toDouble(view.yaw));
    view.pitch = float(o["pitch"].toDouble(view.pitch));
    view.distance = float(o["distance"].toDouble(view.distance));
    for (const QJsonValue &v : o["meshVisible"].toArray()) view.meshVisible.append(v.toBool(true));
    view.selectedMesh = o["selectedMesh"].toInt(-1);
    view.viewMode = o["viewMode"].toInt(0);
    view.paintMode = o["paintMode"].toInt(1);
    view.lockBrushSize = o["lockBrushSize"].toBool(true);
    view.uvOverlay = o["uvOverlay"].toBool(true);
    view.activeTextureSet = o["activeTextureSet"].toString();
    view.activeMap = o["activeMap"].toInt(0);
    view.activeMapName = o["activeMapName"].toString();
    for (const QJsonValue &v : o["meshSets"].toArray()) view.meshSets.append(v.toString());
    view.bumpStrength = float(o["bumpStrength"].toDouble(0.5));
    view.display = o["display"].toInt(0);
    view.orthographic = o["orthographic"].toBool(false);
    view.symmetryX = o["symmetryX"].toBool(false);
    view.environmentLight = o["environmentLight"].toBool(true);
    view.grid = o["grid"].toBool(true);
    view.valid = true;
    return view;
}

bool hasModel(KisImageSP image)
{
    return image && image->annotation(ModelAnnotation);
}

bool load(KisImageSP image, Viewport3DModel *model, View *view)
{
    if (!image) return false;
    KisAnnotationSP m = image->annotation(ModelAnnotation);
    if (!m || !deserializeModel(m->annotation(), model)) return false;
    KisAnnotationSP v = image->annotation(ViewAnnotation);
    *view = v ? deserializeView(v->annotation()) : View();
    return true;
}

void store(KisImageSP image, const QByteArray &modelData, const View &view)
{
    if (!image) return;
    if (!modelData.isEmpty()) {
        image->addAnnotation(new KisAnnotation(ModelAnnotation, QStringLiteral("3D model for the 3D Viewport docker"),
                                               modelData));
    }
    image->addAnnotation(new KisAnnotation(ViewAnnotation, QStringLiteral("3D Viewport camera and mesh state"),
                                           serializeView(view)));
}

} // namespace Viewport3DDocumentState
