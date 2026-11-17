#ifndef SAT_MODEL_3D_H
#define SAT_MODEL_3D_H

#include <Arduino.h>
#include <M5GFX.h>

enum SatModelId {
    SAT_MODEL_NONE = 0,
    SAT_MODEL_ISS,
    SAT_MODEL_TIANGONG,
    SAT_MODEL_TELESCOPE,
    SAT_MODEL_JWST,
    SAT_MODEL_DEEPSPACE,
    SAT_MODEL_ROCKET,
    SAT_MODEL_DFH1,
    SAT_MODEL_BLUEWALKER3,
    SAT_MODEL_WEATHER,
    SAT_MODEL_NAVIGATION,
    SAT_MODEL_COMMUNICATION,
    SAT_MODEL_DEBRIS,
    SAT_MODEL_SPACEPLANE,
    SAT_MODEL_SOLAR_PROBE,
    SAT_MODEL_LANDER,
    SAT_MODEL_ROMAN,
    SAT_MODEL_GAIA,
    SAT_MODEL_IRIDIUM,
    SAT_MODEL_ENVISAT,
    SAT_MODEL_HERSCHEL,
    SAT_MODEL_SENTINEL1,
    SAT_MODEL_FENGYUN4,
    SAT_MODEL_SWIFT,
    SAT_MODEL_HERA
};

class SatModel3DRenderer {
public:
    // 根据卫星名称与图标类型匹配对应的 3D 模型（覆盖全部卫星百科分类）
    static SatModelId resolveModelId(const char* satName, int iconType);

    // 在指定画布中心 (cx, cy) 以半径 radiusPx 绘制带光照与深度排序的 Low-Poly 3D 卫星模型
    static void drawModel(
        LGFX_Sprite* canvas,
        SatModelId modelId,
        int cx,
        int cy,
        float radiusPx,
        float yawDeg,
        float pitchDeg,
        float rollDeg,
        float brightness = 1.0f,
        bool inShadow = false
    );
};

#endif // SAT_MODEL_3D_H
