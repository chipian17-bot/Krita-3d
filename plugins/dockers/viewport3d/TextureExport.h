/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_TEXTURE_EXPORT_H
#define VIEWPORT3D_TEXTURE_EXPORT_H

#include <QImage>
#include <QVector>

#include "ModelLoader.h"

/**
 * Seam padding (edge dilation) for exported textures.
 *
 * Game engines and Blender sample textures with filtering and mipmaps, which
 * mixes in pixels just outside a UV island. If those are background color,
 * the seams show as lines. Padding copies the island edge colors outward.
 */
namespace TextureExport
{
/// Texels covered by the UV triangles of the meshes in @p include (all if empty), 255 = covered.
QImage uvCoverage(const Viewport3DModel &model, const QVector<bool> &include, const QSize &size);

/// Grows the covered area of @p image by @p pixels, each new ring taking the
/// average color of its covered neighbours. Pixels further out are kept.
void dilate(QImage &image, const QImage &coverage, int pixels);

/// Tangent-space normal map (OpenGL convention, green up) from a height map's
/// gray value. @p strength scales the slopes.
QImage normalFromHeight(const QImage &height, float strength);
}

#endif
