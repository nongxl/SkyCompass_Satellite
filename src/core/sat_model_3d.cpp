#include "sat_model_3d.h"
#include "sat_models_data.h"
#include <math.h>
#include <string.h>

namespace {
    static const int MAX_3D_VERTS = 340;
    static const int MAX_3D_ITEMS = 460;

    static float s_projX[MAX_3D_VERTS];
    static float s_projY[MAX_3D_VERTS];
    static float s_rotZ[MAX_3D_VERTS];
    static float s_rotX[MAX_3D_VERTS];
    static float s_rotY[MAX_3D_VERTS];

    struct SortablePrim {
        uint16_t idx;
        float depthZ;
        uint16_t color565;
        uint8_t isLine;
    };
    static SortablePrim s_sortPrims[MAX_3D_ITEMS];

    inline bool strContainsIgnoreCase(const char* hay, const char* needle) {
        if (!hay || !needle) return false;
        size_t nlen = strlen(needle);
        if (nlen == 0) return true;
        for (const char* p = hay; *p; ++p) {
            size_t i = 0;
            while (i < nlen && p[i] != '\0') {
                char c1 = p[i];
                char c2 = needle[i];
                if (c1 >= 'a' && c1 <= 'z') c1 -= 32;
                if (c2 >= 'a' && c2 <= 'z') c2 -= 32;
                if (c1 != c2) break;
                i++;
            }
            if (i == nlen) return true;
        }
        return false;
    }

    inline uint16_t packRGB565(uint16_t r8, uint16_t g8, uint16_t b8) {
        return ((r8 & 0xF8) << 8) | ((g8 & 0xFC) << 3) | (b8 >> 3);
    }
}

SatModelId SatModel3DRenderer::resolveModelId(const char* satName, int iconType) {
    if (satName) {
        if (strContainsIgnoreCase(satName, "ISS") || strContainsIgnoreCase(satName, "ZARYA")) {
            return SAT_MODEL_ISS;
        }
        if (strContainsIgnoreCase(satName, "TIANGONG") || strContainsIgnoreCase(satName, "CSS") ||
            strContainsIgnoreCase(satName, "TIANHE")) {
            return SAT_MODEL_TIANGONG;
        }
        if (strContainsIgnoreCase(satName, "JWST") || strContainsIgnoreCase(satName, "WEBB")) {
            return SAT_MODEL_JWST;
        }
        if (strContainsIgnoreCase(satName, "BLUEWALKER")) {
            return SAT_MODEL_BLUEWALKER3;
        }
        if (strContainsIgnoreCase(satName, "DFH-1") || strContainsIgnoreCase(satName, "DONG FANG HONG")) {
            return SAT_MODEL_DFH1;
        }
        if (strContainsIgnoreCase(satName, "ROMAN") || strContainsIgnoreCase(satName, "NGRST") ||
            strContainsIgnoreCase(satName, "WFIRST")) {
            return SAT_MODEL_ROMAN;
        }
        if (strContainsIgnoreCase(satName, "GAIA")) {
            return SAT_MODEL_GAIA;
        }
        if (strContainsIgnoreCase(satName, "IRIDIUM")) {
            return SAT_MODEL_IRIDIUM;
        }
        if (strContainsIgnoreCase(satName, "ENVISAT")) {
            return SAT_MODEL_ENVISAT;
        }
        if (strContainsIgnoreCase(satName, "HERSCHEL")) {
            return SAT_MODEL_HERSCHEL;
        }
        if (strContainsIgnoreCase(satName, "SENTINEL-1") || strContainsIgnoreCase(satName, "SENTINEL 1")) {
            return SAT_MODEL_SENTINEL1;
        }
        if (strContainsIgnoreCase(satName, "FENGYUN-4") || strContainsIgnoreCase(satName, "FY-4")) {
            return SAT_MODEL_FENGYUN4;
        }
        if (strContainsIgnoreCase(satName, "SWIFT")) {
            return SAT_MODEL_SWIFT;
        }
        if (strContainsIgnoreCase(satName, "HERA")) {
            return SAT_MODEL_HERA;
        }
    }
    switch (iconType) {
        case 0:  return SAT_MODEL_COMMUNICATION; // ICON_SATELLITE
        case 1:  return SAT_MODEL_ISS;           // ICON_STATION
        case 2:  return SAT_MODEL_TELESCOPE;     // ICON_TELESCOPE
        case 3:  return SAT_MODEL_DEEPSPACE;     // ICON_DEEPSPACE
        case 4:  return SAT_MODEL_ROCKET;        // ICON_ROCKET
        case 5:  return SAT_MODEL_DFH1;          // ICON_DFH1
        case 6:  return SAT_MODEL_BLUEWALKER3;   // ICON_BLUEWALKER3
        case 7:  return SAT_MODEL_WEATHER;       // ICON_WEATHER
        case 8:  return SAT_MODEL_NAVIGATION;    // ICON_NAVIGATION
        case 9:  return SAT_MODEL_COMMUNICATION; // ICON_COMMUNICATION
        case 10: return SAT_MODEL_DEBRIS;        // ICON_DEBRIS
        case 11: return SAT_MODEL_SPACEPLANE;    // ICON_SPACEPLANE
        case 12: return SAT_MODEL_SOLAR_PROBE;   // ICON_SOLAR_PROBE
        case 14: return SAT_MODEL_LANDER;        // ICON_LANDER
        default: return SAT_MODEL_COMMUNICATION; // 兜底通用卫星
    }
}

void SatModel3DRenderer::drawModel(
    LGFX_Sprite* canvas,
    SatModelId modelId,
    int cx,
    int cy,
    float radiusPx,
    float yawDeg,
    float pitchDeg,
    float rollDeg,
    float brightness,
    bool inShadow
) {
    if (!canvas || modelId == SAT_MODEL_NONE || radiusPx < 2.0f || brightness <= 0.02f) {
        return;
    }

    const SatModel3DDef* def = nullptr;
    switch (modelId) {
        case SAT_MODEL_ISS:           def = &MODEL_ISS_DEF; break;
        case SAT_MODEL_TIANGONG:      def = &MODEL_TIANGONG_DEF; break;
        case SAT_MODEL_TELESCOPE:     def = &MODEL_TELESCOPE_DEF; break;
        case SAT_MODEL_JWST:          def = &MODEL_JWST_DEF; break;
        case SAT_MODEL_DEEPSPACE:     def = &MODEL_DEEPSPACE_DEF; break;
        case SAT_MODEL_ROCKET:        def = &MODEL_ROCKET_DEF; break;
        case SAT_MODEL_DFH1:          def = &MODEL_DFH1_DEF; break;
        case SAT_MODEL_BLUEWALKER3:   def = &MODEL_BLUEWALKER3_DEF; break;
        case SAT_MODEL_WEATHER:       def = &MODEL_WEATHER_DEF; break;
        case SAT_MODEL_NAVIGATION:    def = &MODEL_NAVIGATION_DEF; break;
        case SAT_MODEL_COMMUNICATION: def = &MODEL_COMMUNICATION_DEF; break;
        case SAT_MODEL_DEBRIS:        def = &MODEL_DEBRIS_DEF; break;
        case SAT_MODEL_SPACEPLANE:    def = &MODEL_SPACEPLANE_DEF; break;
        case SAT_MODEL_SOLAR_PROBE:   def = &MODEL_SOLAR_PROBE_DEF; break;
        case SAT_MODEL_LANDER:        def = &MODEL_LANDER_DEF; break;
        case SAT_MODEL_ROMAN:         def = &MODEL_ROMAN_DEF; break;
        case SAT_MODEL_GAIA:          def = &MODEL_GAIA_DEF; break;
        case SAT_MODEL_IRIDIUM:       def = &MODEL_IRIDIUM_DEF; break;
        case SAT_MODEL_ENVISAT:       def = &MODEL_ENVISAT_DEF; break;
        case SAT_MODEL_HERSCHEL:      def = &MODEL_HERSCHEL_DEF; break;
        case SAT_MODEL_SENTINEL1:     def = &MODEL_SENTINEL1_DEF; break;
        case SAT_MODEL_FENGYUN4:      def = &MODEL_FENGYUN4_DEF; break;
        case SAT_MODEL_SWIFT:         def = &MODEL_SWIFT_DEF; break;
        case SAT_MODEL_HERA:          def = &MODEL_HERA_DEF; break;
        default: return;
    }

    if (!def || def->vertCount == 0 || def->vertCount > MAX_3D_VERTS ||
        (def->faceCount + def->lineCount) > MAX_3D_ITEMS) {
        return;
    }

    const float deg2rad = 0.0174532925f;
    float yr = yawDeg * deg2rad;
    float pr = pitchDeg * deg2rad;
    float rr = rollDeg * deg2rad;

    float cyaw = cosf(yr), syaw = sinf(yr);
    float cpch = cosf(pr), spch = sinf(pr);
    float crol = cosf(rr), srol = sinf(rr);

    // 组合旋转矩阵 R = Rz(roll) * Rx(pitch) * Ry(yaw)
    float r00 = crol * cyaw - srol * spch * syaw;
    float r01 = -srol * cpch;
    float r02 = crol * syaw + srol * spch * cyaw;

    float r10 = srol * cyaw + crol * spch * syaw;
    float r11 = crol * cpch;
    float r12 = srol * syaw - crol * spch * cyaw;

    float r20 = -cpch * syaw;
    float r21 = spch;
    float r22 = cpch * cyaw;

    // 1. 顶点变换与微透视投影（Camera 在 +Z 方向，Screen Y 向下）
    uint16_t vCount = def->vertCount;
    for (uint16_t i = 0; i < vCount; i++) {
        SatVec3f v = def->verts[i];
        float tx = r00 * v.x + r01 * v.y + r02 * v.z;
        float ty = r10 * v.x + r11 * v.y + r12 * v.z;
        float tz = r20 * v.x + r21 * v.y + r22 * v.z;

        s_rotX[i] = tx;
        s_rotY[i] = ty;
        s_rotZ[i] = tz;

        float denom = 1.0f - tz * 0.16f;
        if (denom < 0.35f) denom = 0.35f;
        float pScale = radiusPx / denom;

        s_projX[i] = (float)cx + tx * pScale;
        s_projY[i] = (float)cy - ty * pScale;
    }

    // 固定定向太阳光方向（右上方略偏镜头前方）
    const float lx = 0.42f;
    const float ly = 0.62f;
    const float lz = 0.66f;
    if (brightness > 1.0f) brightness = 1.0f;

    const float cw = (float)canvas->width();
    const float ch = (float)canvas->height();
    int visibleCount = 0;

    // 2. 三角面片光照计算、视口/退化三角形剔除、背面剔除与深度收集
    uint16_t fCount = def->faceCount;
    for (uint16_t i = 0; i < fCount; i++) {
        SatTriFace3D f = def->faces[i];
        uint16_t i0 = f.i0, i1 = f.i1, i2 = f.i2;

        float sx0 = s_projX[i0], sy0 = s_projY[i0];
        float sx1 = s_projX[i1], sy1 = s_projY[i1];
        float sx2 = s_projX[i2], sy2 = s_projY[i2];

        if ((sx0 < 0.0f && sx1 < 0.0f && sx2 < 0.0f) ||
            (sx0 >= cw && sx1 >= cw && sx2 >= cw) ||
            (sy0 < 0.0f && sy1 < 0.0f && sy2 < 0.0f) ||
            (sy0 >= ch && sy1 >= ch && sy2 >= ch)) {
            continue;
        }

        float crossScreen = (sx1 - sx0) * (sy2 - sy0) - (sy1 - sy0) * (sx2 - sx0);
        bool doubleSided = (f.flags & 0x01) != 0;
        if (!doubleSided) {
            if (crossScreen > -0.30f) continue;
        } else if (fabsf(crossScreen) < 0.30f) {
            continue;
        }

        float ux = s_rotX[i1] - s_rotX[i0];
        float uy = s_rotY[i1] - s_rotY[i0];
        float uz = s_rotZ[i1] - s_rotZ[i0];
        float vx = s_rotX[i2] - s_rotX[i0];
        float vy = s_rotY[i2] - s_rotY[i0];
        float vz = s_rotZ[i2] - s_rotZ[i0];

        float nx = uy * vz - uz * vy;
        float ny = uz * vx - ux * vz;
        float nz = ux * vy - uy * vx;
        float nLen = sqrtf(nx * nx + ny * ny + nz * nz);
        float ndotl = 0.5f;
        if (nLen > 1e-5f) {
            float invN = 1.0f / nLen;
            ndotl = (nx * lx + ny * ly + nz * lz) * invN;
            if (doubleSided) {
                ndotl = fabsf(ndotl);
            } else if (ndotl < 0.0f) {
                ndotl = 0.0f;
            }
        }

        float lit = (f.flags & 0x02) ? (0.48f + 0.65f * ndotl) : (0.42f + 0.58f * ndotl);
        if (lit > 1.15f) lit = 1.15f;

        float rF = (float)f.r * lit * brightness;
        float gF = (float)f.g * lit * brightness;
        float bF = (float)f.b * lit * brightness;

        if (inShadow) {
            float lum = (rF * 0.299f + gF * 0.587f + bF * 0.114f) * 0.55f;
            rF = lum * 0.72f;
            gF = lum * 0.85f;
            bF = lum * 1.18f;
        }

        uint16_t r8 = (rF > 255.0f) ? 255 : (uint16_t)rF;
        uint16_t g8 = (gF > 255.0f) ? 255 : (uint16_t)gF;
        uint16_t b8 = (bF > 255.0f) ? 255 : (uint16_t)bF;

        s_sortPrims[visibleCount].idx = i;
        s_sortPrims[visibleCount].depthZ = (s_rotZ[i0] + s_rotZ[i1] + s_rotZ[i2]) * 0.333333f;
        s_sortPrims[visibleCount].color565 = packRGB565(r8, g8, b8);
        s_sortPrims[visibleCount].isLine = 0;
        visibleCount++;
    }

    // 3. 收集锐利结构线条（仅在半径 >= 9px 时绘制边框/桁架线，避免缩小时糊成一团）
    if (radiusPx >= 9.0f && def->lineCount > 0) {
        uint16_t lCount = def->lineCount;
        for (uint16_t i = 0; i < lCount; i++) {
            SatLine3D ln = def->lines[i];
            float sx0 = s_projX[ln.i0], sy0 = s_projY[ln.i0];
            float sx1 = s_projX[ln.i1], sy1 = s_projY[ln.i1];
            if ((sx0 < 0.0f && sx1 < 0.0f) || (sx0 >= cw && sx1 >= cw) ||
                (sy0 < 0.0f && sy1 < 0.0f) || (sy0 >= ch && sy1 >= ch)) {
                continue;
            }
            float dx = sx1 - sx0;
            float dy = sy1 - sy0;
            if (dx * dx + dy * dy < 1.5f) continue;

            float rF = (float)ln.r * brightness;
            float gF = (float)ln.g * brightness;
            float bF = (float)ln.b * brightness;
            if (inShadow) {
                float lum = (rF * 0.299f + gF * 0.587f + bF * 0.114f) * 0.55f;
                rF = lum * 0.72f;
                gF = lum * 0.85f;
                bF = lum * 1.18f;
            }

            uint16_t r8 = (rF > 255.0f) ? 255 : (uint16_t)rF;
            uint16_t g8 = (gF > 255.0f) ? 255 : (uint16_t)gF;
            uint16_t b8 = (bF > 255.0f) ? 255 : (uint16_t)bF;

            s_sortPrims[visibleCount].idx = i;
            s_sortPrims[visibleCount].depthZ = (s_rotZ[ln.i0] + s_rotZ[ln.i1]) * 0.5f + 0.006f;
            s_sortPrims[visibleCount].color565 = packRGB565(r8, g8, b8);
            s_sortPrims[visibleCount].isLine = 1;
            visibleCount++;
        }
    }

    // 4. 画家算法（按深度 Z 从远到近插入排序）
    for (int i = 1; i < visibleCount; i++) {
        SortablePrim key = s_sortPrims[i];
        int j = i - 1;
        while (j >= 0 && s_sortPrims[j].depthZ > key.depthZ) {
            s_sortPrims[j + 1] = s_sortPrims[j];
            j--;
        }
        s_sortPrims[j + 1] = key;
    }

    // 5. 光栅化填充三角面片与结构线段
    for (int i = 0; i < visibleCount; i++) {
        if (s_sortPrims[i].isLine) {
            SatLine3D ln = def->lines[s_sortPrims[i].idx];
            canvas->drawLine(
                (int)lroundf(s_projX[ln.i0]), (int)lroundf(s_projY[ln.i0]),
                (int)lroundf(s_projX[ln.i1]), (int)lroundf(s_projY[ln.i1]),
                s_sortPrims[i].color565
            );
        } else {
            SatTriFace3D f = def->faces[s_sortPrims[i].idx];
            canvas->fillTriangle(
                (int)lroundf(s_projX[f.i0]), (int)lroundf(s_projY[f.i0]),
                (int)lroundf(s_projX[f.i1]), (int)lroundf(s_projY[f.i1]),
                (int)lroundf(s_projX[f.i2]), (int)lroundf(s_projY[f.i2]),
                s_sortPrims[i].color565
            );
        }
    }
}
