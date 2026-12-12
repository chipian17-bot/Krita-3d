/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ModelLoader.h"

#include <QFile>
#include <QStringList>

#include <klocalizedstring.h>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/material.h>
#include <assimp/scene.h>

#include <limits>

namespace
{
QVector3D toQt(const aiVector3D &v)
{
    return QVector3D(v.x, v.y, v.z);
}

void expandBounds(QVector3D &mn, QVector3D &mx, const QVector3D &p)
{
    mn.setX(qMin(mn.x(), p.x()));
    mn.setY(qMin(mn.y(), p.y()));
    mn.setZ(qMin(mn.z(), p.z()));
    mx.setX(qMax(mx.x(), p.x()));
    mx.setY(qMax(mx.y(), p.y()));
    mx.setZ(qMax(mx.z(), p.z()));
}
} // namespace

bool ModelLoader::load(const QString &path, Viewport3DModel &model, QString *error)
{
    Assimp::Importer importer;
    // Points and lines cannot be painted on, drop them early.
    importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, aiPrimitiveType_POINT | aiPrimitiveType_LINE);
    // keep one entry per mesh instead of merging meshes that share a material
    importer.SetPropertyBool(AI_CONFIG_PP_PTV_KEEP_HIERARCHY, true);

    const unsigned int flags = aiProcess_Triangulate
            | aiProcess_PreTransformVertices // bake the node hierarchy into world space
            | aiProcess_GenSmoothNormals
            | aiProcess_JoinIdenticalVertices
            | aiProcess_SortByPType
            | aiProcess_ValidateDataStructure;

    const aiScene *scene = importer.ReadFile(QFile::encodeName(path).constData(), flags);
    if (!scene || !scene->mRootNode || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)) {
        if (error) {
            *error = QString::fromUtf8(importer.GetErrorString());
        }
        return false;
    }

    Viewport3DModel result;
    result.sourcePath = path;
    const float inf = std::numeric_limits<float>::max();
    result.boundsMin = QVector3D(inf, inf, inf);
    result.boundsMax = -result.boundsMin;

    for (unsigned int m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh *src = scene->mMeshes[m];
        if (!(src->mPrimitiveTypes & aiPrimitiveType_TRIANGLE) || src->mNumFaces == 0) {
            continue;
        }

        Viewport3DMesh mesh;
        mesh.name = QString::fromUtf8(src->mName.C_Str());
        if (mesh.name.isEmpty()) {
            mesh.name = i18n("Mesh %1", m + 1);
        }
        if (src->mMaterialIndex < scene->mNumMaterials) {
            mesh.material = QString::fromUtf8(scene->mMaterials[src->mMaterialIndex]->GetName().C_Str());
        }
        mesh.hasUVs = src->HasTextureCoords(0);
        mesh.boundsMin = QVector3D(inf, inf, inf);
        mesh.boundsMax = -mesh.boundsMin;
        mesh.vertices.reserve(int(src->mNumFaces) * 3 * Viewport3DMesh::FloatsPerVertex);

        static const float bary[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

        for (unsigned int f = 0; f < src->mNumFaces; ++f) {
            const aiFace &face = src->mFaces[f];
            if (face.mNumIndices != 3) {
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                const unsigned int idx = face.mIndices[k];
                const QVector3D p = toQt(src->mVertices[idx]);
                const QVector3D n = src->HasNormals() ? toQt(src->mNormals[idx]) : QVector3D(0, 1, 0);
                const aiVector3D uv = mesh.hasUVs ? src->mTextureCoords[0][idx] : aiVector3D(0, 0, 0);

                mesh.vertices << p.x() << p.y() << p.z()
                              << n.x() << n.y() << n.z()
                              << uv.x << uv.y
                              << bary[k][0] << bary[k][1] << bary[k][2];

                expandBounds(mesh.boundsMin, mesh.boundsMax, p);
            }
            mesh.vertexCount += 3;
        }

        if (mesh.vertexCount == 0) {
            continue;
        }

        expandBounds(result.boundsMin, result.boundsMax, mesh.boundsMin);
        expandBounds(result.boundsMin, result.boundsMax, mesh.boundsMax);
        result.meshes.append(mesh);
    }

    if (result.meshes.isEmpty()) {
        if (error) {
            *error = i18n("The file does not contain any triangle meshes.");
        }
        return false;
    }

    model = result;
    return true;
}

QString Viewport3DMesh::textureSetKey() const
{
    // Assimp names the material it makes up for files without any "DefaultMaterial"
    if (material.isEmpty() || material == QLatin1String(AI_DEFAULT_MATERIAL_NAME)) {
        return name;
    }
    return material;
}

QStringList Viewport3DModel::textureSetKeys() const
{
    QStringList keys;
    for (const Viewport3DMesh &mesh : meshes) {
        const QString key = mesh.textureSetKey();
        if (!keys.contains(key)) keys.append(key);
    }
    return keys;
}

QString ModelLoader::fileDialogFilter()
{
    Assimp::Importer importer;
    aiString list;
    importer.GetExtensionList(list); // "*.3ds;*.obj;..."
    const QString all = QString::fromUtf8(list.C_Str()).replace(';', ' ');
    return i18n("3D models (%1)", all) + QStringLiteral(";;")
            + i18n("Common formats (*.obj *.fbx *.gltf *.glb *.dae *.ply *.stl)") + QStringLiteral(";;")
            + i18n("All files (*)");
}
