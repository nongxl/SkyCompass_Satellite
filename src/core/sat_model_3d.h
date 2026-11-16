#ifndef SAT_MODEL_3D_H
#define SAT_MODEL_3D_H

#include <Arduino.h>
#include <M5GFX.h>

enum SatModelId {
    SAT_MODEL_NONE = 0,
    SAT_MODEL_ISS,
    SAT_MODEL_TIANGONG
};

class SatModel3DRenderer {
public:
    // 根据卫星名称与图标类型匹配对应的 3D 模型（第一步支持 ISS 与 Tiangong）
    static SatModelId resolveModelId(const char* satName, int iconType);

    // 在指定画布中心 (cx, cy) 以半径 radiusPx 绘制带光照与深度排序的 Low-Poly 3D 卫星模型
    // yawDeg / pitchDeg / rollDeg 为欧拉角（度）
    // brightness: 0.0f ~ 1.0f（用于过渡淡入或呼吸效果）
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

