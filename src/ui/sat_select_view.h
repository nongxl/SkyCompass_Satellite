#ifndef SAT_SELECT_VIEW_H
#define SAT_SELECT_VIEW_H

#include <Arduino.h>
#include <vector>
#include <M5GFX.h>
#include "core/i18n.h"
#include "core/encyclopedia.h"
#include "core/recent_launch_item.h"



struct FilterCategoryItem {
    const char* name_zh;
    const char* name_en;
    const char* name_ja;
    const char* name_es;
    Category cat;
    uint32_t flag;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint16_t textColor;
    uint8_t specialType;
};

class SatSelectView {
public:
    SatSelectView();

    void draw(LGFX_Sprite* canvas);
    void drawCategoryFilterDialog(LGFX_Sprite* canvas);
    void updateFilteredList();
    void releasePreviewCalc();

    // 3D 360° 预览卡片接口
    bool is3DInspectOpen() const { return _inspect3DOpen; }
    void open3DInspect(const String& satName, int iconType, uint16_t color);
    void close3DInspect();
    void rotate3DInspect(float dYaw, float dPitch);
    void zoom3DInspect(float dZoom);
    void reset3DInspect();

private:
    bool _inspect3DOpen = false;
    bool _inspectClosing = false;
    uint32_t _inspectAnimStartMs = 0;
    float _inspectAnimProgress = 0.0f;
    int _logoOriginX = 153;
    int _logoOriginY = 39;

    String _inspectSatName;
    int _inspectIconType = 0;
    uint16_t _inspectColor = 0xFFFF;
    float _inspectTargetYaw = -32.0f;
    float _inspectTargetPitch = 30.0f;
    float _inspectYaw = -32.0f;
    float _inspectPitch = 30.0f;
    float _inspectRoll = 0.0f;
    float _inspectZoom = 1.0f;
    float _inspectTargetZoom = 1.0f;

    void draw3DInspectModal(LGFX_Sprite* canvas);
};

#endif // SAT_SELECT_VIEW_H
