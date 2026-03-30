#pragma once
#include "structs.h"

namespace math {
    inline bool WorldToScreen(const Vector3& pos, Vector2& screen, const view_matrix_t& matrix, int width, int height) {
        if (width <= 0 || height <= 0) {
            return false;
        }

        const float clip_x = matrix.matrix[0][0] * pos.x + matrix.matrix[0][1] * pos.y + matrix.matrix[0][2] * pos.z + matrix.matrix[0][3];
        const float clip_y = matrix.matrix[1][0] * pos.x + matrix.matrix[1][1] * pos.y + matrix.matrix[1][2] * pos.z + matrix.matrix[1][3];
        const float clip_z = matrix.matrix[2][0] * pos.x + matrix.matrix[2][1] * pos.y + matrix.matrix[2][2] * pos.z + matrix.matrix[2][3];
        const float clip_w = matrix.matrix[3][0] * pos.x + matrix.matrix[3][1] * pos.y + matrix.matrix[3][2] * pos.z + matrix.matrix[3][3];

        if (!std::isfinite(clip_x) || !std::isfinite(clip_y) || !std::isfinite(clip_z) || !std::isfinite(clip_w)) {
            return false;
        }
        if (clip_w <= 0.001f) {
            return false;
        }

        const float inv_w = 1.0f / clip_w;
        const float ndc_x = clip_x * inv_w;
        const float ndc_y = clip_y * inv_w;
        if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y)) {
            return false;
        }

        const float half_w = static_cast<float>(width) * 0.5f;
        const float half_h = static_cast<float>(height) * 0.5f;
        screen.x = half_w + ndc_x * half_w;
        screen.y = half_h - ndc_y * half_h;
        return std::isfinite(screen.x) && std::isfinite(screen.y);
    }
}
