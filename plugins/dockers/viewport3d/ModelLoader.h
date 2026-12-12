/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_MODEL_LOADER_H
#define VIEWPORT3D_MODEL_LOADER_H

#include <QString>
#include <QStringList>
#include <QVector>
#include <QVector3D>

/**
 * One triangle mesh of an imported model, already in world space.
 *
 * Vertices are de-indexed (three per triangle) so that every vertex can carry
 * barycentric coordinates for the wireframe shader. Layout per vertex:
 *   position (3), normal (3), uv (2), barycentric (3)  = 11 floats
 */
struct Viewport3DMesh
{
    static constexpr int FloatsPerVertex = 11;

    QString name;
    QString material;   ///< material name from the file, may be empty
    QVector<float> vertices;
    int vertexCount {0};
    bool hasUVs {false};
    QVector3D boundsMin;
    QVector3D boundsMax;

    /// Meshes with the same key share one texture set (one layer group).
    /// That is the material, or the mesh itself when it has no named material.
    QString textureSetKey() const;
};

struct Viewport3DModel
{
    QString sourcePath;
    QVector<Viewport3DMesh> meshes;
    QVector3D boundsMin;
    QVector3D boundsMax;

    bool isEmpty() const { return meshes.isEmpty(); }

    /// Texture set keys in mesh order, without duplicates.
    QStringList textureSetKeys() const;
};

namespace ModelLoader
{
/// Loads any format Assimp understands (OBJ, FBX, glTF/GLB, DAE, PLY, STL, ...).
/// Returns false and fills @p error on failure.
bool load(const QString &path, Viewport3DModel &model, QString *error);

/// File dialog filter listing the extensions Assimp supports.
QString fileDialogFilter();
}

#endif
