#include "santa_tracker.h"
#include "earth_renderer.h"
#include "i18n.h"
#include "santa_sprite_data.h"
#include <time.h>
#include <math.h>

SantaPhase SantaTracker::s_phase = SantaPhase::INACTIVE;
SantaTelemetry SantaTracker::s_telemetry = {0.0, 0.0, 450.0, 0.0f, 99999.0f, false, -1, -1};
int16_t SantaTracker::s_simYear = 2026;
uint8_t SantaTracker::s_simMonth = 1;
uint8_t SantaTracker::s_simDay = 1;
uint8_t SantaTracker::s_simHour = 0;
uint8_t SantaTracker::s_simMinute = 0;
uint8_t SantaTracker::s_simSecond = 0;

int16_t SantaTracker::s_deliveredYear = 0;
float SantaTracker::s_deliveredUserLat = 999.0f;
float SantaTracker::s_deliveredUserLon = 999.0f;
uint32_t SantaTracker::s_deliveryAnimStartMs = 0;
bool SantaTracker::s_isDelivering = false;
bool SantaTracker::s_deliveryArmed = true;
bool SantaTracker::s_hasDeliveredPresent = false;
bool SantaTracker::s_showDeliveryBanner = false;
int16_t SantaTracker::s_prepRadioYear = 0;
int SantaTracker::s_rudolphScreenX = -100;
int SantaTracker::s_rudolphScreenY = -100;

// 24 个全球环球巡游基础航点 (按自东向西太阳时区推进)
struct Waypoint {
    float lat;
    float lon;
};

static const Waypoint s_globalWaypoints[24] = {
    { 90.0f,    0.0f },    // 0: 北极起点 (North Pole Launch)
    { -36.85f, 174.76f },  // 1: 新西兰奥克兰 (Auckland)
    { -33.87f, 151.21f },  // 2: 澳大利亚悉尼 (Sydney)
    { 35.68f,  139.77f },  // 3: 日本东京 (Tokyo)
    { 37.56f,  126.97f },  // 4: 韩国首尔 (Seoul)
    { 39.90f,  116.40f },  // 5: 中国北京 (Beijing)
    { 22.82f,  108.32f },  // 6: 中国华南/南宁 (Nanning)
    { 13.75f,  100.50f },  // 7: 泰国曼谷 (Bangkok)
    { 28.61f,   77.20f },  // 8: 印度新德里 (New Delhi)
    { 25.20f,   55.27f },  // 9: 阿联酋迪拜 (Dubai)
    { -1.29f,   36.82f },  // 10: 肯尼亚内罗毕 (Nairobi)
    { -33.92f,  18.42f },  // 11: 南非开普敦 (Cape Town)
    { 30.04f,   31.23f },  // 12: 埃及开罗 (Cairo)
    { 55.75f,   37.62f },  // 13: 俄罗斯莫斯科 (Moscow)
    { 52.52f,   13.40f },  // 14: 德国柏林 (Berlin)
    { 48.85f,    2.35f },  // 15: 法国巴黎 (Paris)
    { 51.50f,   -0.12f },  // 16: 英国伦敦 (London)
    { 64.14f,  -21.94f },  // 17: 冰岛雷克雅未克 (Reykjavik)
    { 40.71f,  -74.00f },  // 18: 美国纽约 (New York)
    { 41.87f,  -87.62f },  // 19: 美国芝加哥 (Chicago)
    { 34.05f, -118.24f },  // 20: 美国洛杉矶 (Los Angeles)
    { -22.90f, -43.17f },  // 21: 巴西里约热内卢 (Rio de Janeiro)
    { 21.30f, -157.85f },  // 22: 太平洋夏威夷檀香山 (Honolulu)
    { 90.0f,    0.0f }     // 23: 北极终点 (Return to North Pole)
};

void SantaTracker::init() {
    s_phase = SantaPhase::INACTIVE;
    s_deliveredYear = 0;
    s_deliveryAnimStartMs = 0;
    s_isDelivering = false;
    s_deliveryArmed = true;
    s_prepRadioYear = 0;
}

double SantaTracker::calculateHaversineKm(double lat1, double lon1, double lat2, double lon2) {
    double dLat = (lat2 - lat1) * DEG_TO_RAD;
    double dLon = (lon2 - lon1) * DEG_TO_RAD;
    double a = sin(dLat / 2.0) * sin(dLat / 2.0) +
               cos(lat1 * DEG_TO_RAD) * cos(lat2 * DEG_TO_RAD) *
               sin(dLon / 2.0) * sin(dLon / 2.0);
    double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
    return 6371.0 * c;
}

void SantaTracker::update(double continuousSimTime, double userLat, double userLon, bool isUserLocationValid) {
    time_t rawTime = (time_t)continuousSimTime;
    struct tm t;
    gmtime_r(&rawTime, &t);

    s_simYear = (int16_t)(t.tm_year + 1900);
    s_simMonth = (uint8_t)(t.tm_mon + 1);
    s_simDay = (uint8_t)t.tm_mday;
    s_simHour = (uint8_t)t.tm_hour;
    s_simMinute = (uint8_t)t.tm_min;
    s_simSecond = (uint8_t)t.tm_sec;

    // 状态判定
    if (s_simMonth != 12) {
        s_phase = SantaPhase::INACTIVE;
        s_isDelivering = false;
        return;
    }

    if (s_simDay < 24) {
        s_phase = SantaPhase::PREPARATION;
        s_isDelivering = false;
    } else if (s_simDay == 24 || s_simDay == 25) {
        s_phase = SantaPhase::MISSION_ACTIVE;
    } else {
        s_phase = SantaPhase::MISSION_COMPLETE;
        s_isDelivering = false;
    }

    // 若进入活跃巡游期，解算雪橇位置与大圆距离
    if (s_phase == SantaPhase::MISSION_ACTIVE) {
        computeInterpolatedPosition(continuousSimTime, userLat, userLon, isUserLocationValid);

        // 礼物投递事件检测
        if (isUserLocationValid && userLat <= 90.0) {
            double dist = calculateHaversineKm(s_telemetry.lat, s_telemetry.lon, userLat, userLon);
            s_telemetry.distToUserKm = (float)dist;

            // 仅在与用户坐标最匹配的单个航段中，雪橇飞掠用户上空 (dist <= 300km) 且武装有效时触发投递
            int bestSeg = getBestSegmentForLocation(userLat, userLon);

            struct tm startTm = {0};
            startTm.tm_year = s_simYear - 1900;
            startTm.tm_mon = 11; // 12月
            startTm.tm_mday = 24;
            startTm.tm_hour = 0;
            startTm.tm_min = 0;
            startTm.tm_sec = 0;
            time_t tStart = mktime(&startTm);
            double secFromStart = continuousSimTime - (double)tStart;
            double uProg = secFromStart / (48.0 * 3600.0);
            int currentSeg = (int)(uProg * 23.0);

            if (currentSeg == bestSeg && dist <= 300.0) {
                if (!s_isDelivering && s_deliveryArmed && (s_deliveredYear != s_simYear)) {
                    s_deliveredYear = s_simYear;
                    s_deliveryArmed = false; // 触发后立即解除武装，一次圣诞巡游仅投递一次！
                    s_deliveredUserLat = (float)userLat;
                    s_deliveredUserLon = (float)userLon;
                    s_deliveryAnimStartMs = millis();
                    s_isDelivering = true;
                    s_hasDeliveredPresent = true;
                    s_showDeliveryBanner = false; // 降落伞刚出舱，不弹横幅，待着陆炸开礼花时再升起
                }
            }
            // 彻底禁止飞离后自动重新武装，杜绝时间机器快进时的循环投递
        } else {
            s_telemetry.distToUserKm = 99999.0f;
        }
    } else {
        s_telemetry.distToUserKm = 99999.0f;
    }

    // 投递动画持续更新：着陆触发横幅，6.5 秒后自动平滑结束动画
    if (s_isDelivering) {
        uint32_t elapsed = millis() - s_deliveryAnimStartMs;
        float prog = (float)elapsed / 4500.0f;
        // 当降落伞落地触地炸开地表金色礼花时 (prog >= 0.90f)，正式升起庆贺横幅
        if (prog >= 0.90f && !s_showDeliveryBanner) {
            s_showDeliveryBanner = true;
        }
        if (elapsed >= 6500) {
            s_isDelivering = false;
        }
    }
}

int SantaTracker::getBestSegmentForLocation(double userLat, double userLon) {
    int bestSegIdx = 5; // 默认段 (中国区)
    double minDist = 1e9;
    for (int i = 0; i < 23; i++) {
        const Waypoint& p1 = s_globalWaypoints[i];
        const Waypoint& p2 = s_globalWaypoints[i + 1];

        // 航段中点 (处理经度大圆跨越)
        float midLat = (p1.lat + p2.lat) * 0.5f;
        float dLon = p2.lon - p1.lon;
        if (dLon > 180.0f) dLon -= 360.0f;
        if (dLon < -180.0f) dLon += 360.0f;
        float midLon = p1.lon + dLon * 0.5f;
        if (midLon > 180.0f) midLon -= 360.0f;
        if (midLon < -180.0f) midLon += 360.0f;

        double dMid = calculateHaversineKm(midLat, midLon, userLat, userLon);
        double d1 = calculateHaversineKm(p1.lat, p1.lon, userLat, userLon);
        double d2 = calculateHaversineKm(p2.lat, p2.lon, userLat, userLon);
        double segDist = dMid * 0.6 + min(d1, d2) * 0.4;

        if (segDist < minDist) {
            minDist = segDist;
            bestSegIdx = i;
        }
    }
    return bestSegIdx;
}

void SantaTracker::computeInterpolatedPosition(double continuousSimTime, double userLat, double userLon, bool userValid) {
    // 12月24日 00:00:00 (UTC) 至 12月25日 23:59:59 (UTC) 共 48 小时
    struct tm startTm = {0};
    startTm.tm_year = s_simYear - 1900;
    startTm.tm_mon = 11; // 12月
    startTm.tm_mday = 24;
    startTm.tm_hour = 0;
    startTm.tm_min = 0;
    startTm.tm_sec = 0;
    time_t tStart = mktime(&startTm);
    double secFromStart = continuousSimTime - (double)tStart;
    double totalSec = 48.0 * 3600.0; // 172800 秒

    double u = secFromStart / totalSec;
    if (u < 0.0) u = 0.0;
    if (u > 1.0) u = 1.0;

    int totalSegments = 23;
    double segProg = u * totalSegments;
    int segIdx = (int)segProg;
    if (segIdx >= totalSegments) segIdx = totalSegments - 1;
    float localT = (float)(segProg - segIdx);

    Waypoint wp1 = s_globalWaypoints[segIdx];
    Waypoint wp2 = s_globalWaypoints[segIdx + 1];
    float interpT = localT;

    // 若用户定位有效，仅在与用户最近的【单个唯一航段】中平滑引入用户坐标
    // 前半段 (localT < 0.5)：从 wp1 飞向用户
    // 后半段 (localT >= 0.5)：从用户飞向 wp2
    // 在 localT = 0.5 时精准飞经用户正上方，其余 22 个航段完全保持既定全球路线
    if (userValid && userLat <= 90.0) {
        int bestSeg = getBestSegmentForLocation(userLat, userLon);
        if (segIdx == bestSeg) {
            if (localT < 0.5f) {
                wp2.lat = (float)userLat;
                wp2.lon = (float)userLon;
                interpT = localT * 2.0f;
            } else {
                wp1.lat = (float)userLat;
                wp1.lon = (float)userLon;
                interpT = (localT - 0.5f) * 2.0f;
            }
        }
    }

    // 球面大圆 Slerp 插值
    float lat1R = wp1.lat * DEG_TO_RAD;
    float lon1R = wp1.lon * DEG_TO_RAD;
    float lat2R = wp2.lat * DEG_TO_RAD;
    float lon2R = wp2.lon * DEG_TO_RAD;

    float x1 = cosf(lat1R) * cosf(lon1R);
    float y1 = cosf(lat1R) * sinf(lon1R);
    float z1 = sinf(lat1R);

    float x2 = cosf(lat2R) * cosf(lon2R);
    float y2 = cosf(lat2R) * sinf(lon2R);
    float z2 = sinf(lat2R);

    float dot = x1 * x2 + y1 * y2 + z1 * z2;
    if (dot > 0.9999f) dot = 0.9999f;
    if (dot < -0.9999f) dot = -0.9999f;
    float omega = acosf(dot);
    float sinOmega = sinf(omega);

    float cx, cy, cz;
    if (sinOmega > 1e-4f) {
        float scale1 = sinf((1.0f - interpT) * omega) / sinOmega;
        float scale2 = sinf(interpT * omega) / sinOmega;
        cx = scale1 * x1 + scale2 * x2;
        cy = scale1 * y1 + scale2 * y2;
        cz = scale1 * z1 + scale2 * z2;
    } else {
        cx = x1 * (1.0f - interpT) + x2 * interpT;
        cy = y1 * (1.0f - interpT) + y2 * interpT;
        cz = z1 * (1.0f - interpT) + z2 * interpT;
    }

    float norm = sqrtf(cx * cx + cy * cy + cz * cz);
    if (norm > 1e-6f) {
        cx /= norm; cy /= norm; cz /= norm;
    }

    float curLat = asinf(cz) * RAD_TO_DEG;
    float curLon = atan2f(cy, cx) * RAD_TO_DEG;

    s_telemetry.lat = curLat;
    s_telemetry.lon = curLon;
    s_telemetry.altKm = 450.0;

    // 计算飞行航向角
    float dLonH = (wp2.lon - curLon) * DEG_TO_RAD;
    float yH = sinf(dLonH) * cosf(wp2.lat * DEG_TO_RAD);
    float xH = cosf(curLat * DEG_TO_RAD) * sinf(wp2.lat * DEG_TO_RAD) -
               sinf(curLat * DEG_TO_RAD) * cosf(wp2.lat * DEG_TO_RAD) * cosf(dLonH);
    float heading = atan2f(yH, xH) * RAD_TO_DEG;
    if (heading < 0.0f) heading += 360.0f;
    s_telemetry.headingDeg = heading;
}

SantaPhase SantaTracker::getPhase() { return s_phase; }
bool SantaTracker::isDecember() { return (s_simMonth == 12); }
bool SantaTracker::isMissionActive() { return (s_phase == SantaPhase::MISSION_ACTIVE); }
const SantaTelemetry& SantaTracker::getTelemetry() { return s_telemetry; }
void SantaTracker::getCurrentCoord(float& outLat, float& outLon) {
    outLat = (float)s_telemetry.lat;
    outLon = (float)s_telemetry.lon;
}
bool SantaTracker::isDeliveringGift() { return s_isDelivering; }
bool SantaTracker::isDeliveryBannerActive() { return s_showDeliveryBanner; }
void SantaTracker::dismissDeliveryBanner() { s_showDeliveryBanner = false; }
float SantaTracker::getDeliveryProgress() {
    if (!s_isDelivering) return 0.0f;
    uint32_t elapsed = millis() - s_deliveryAnimStartMs;
    float prog = (float)elapsed / 4500.0f;
    return (prog > 1.0f) ? 1.0f : prog;
}

time_t SantaTracker::getFlybyTimeForLocation(double userLat, double userLon) {
    time_t nowSec = time(nullptr);
    struct tm t;
    gmtime_r(&nowSec, &t);
    int currentYear = t.tm_year + 1900;
    if (currentYear < 2024) currentYear = 2026;

    int bestSegIdx = getBestSegmentForLocation(userLat, userLon);

    // 航段前半段为起点飞向用户，在 localT = 0.5 处正临用户头顶
    // 设置跳转时刻为飞抵头顶前约 15 秒，让用户完整观赏雪橇迎面飞来、投弹、伞降及地表开花的完整过程
    double totalSec = 48.0 * 3600.0;
    double secPerSeg = totalSec / 23.0; // 约 7513 秒
    double leadSec = 15.0; // 提前 15 秒
    double segProgTarget = (double)bestSegIdx + 0.5 - (leadSec / secPerSeg);
    if (segProgTarget < 0.0) segProgTarget = 0.0;

    double targetSecFromStart = (segProgTarget / 23.0) * totalSec;

    struct tm startTm = {0};
    startTm.tm_year = currentYear - 1900;
    startTm.tm_mon = 11; // 12月
    startTm.tm_mday = 24;
    startTm.tm_hour = 0;
    startTm.tm_min = 0;
    startTm.tm_sec = 0;
    time_t tStart = mktime(&startTm);

    return tStart + (time_t)targetSecFromStart;
}

void SantaTracker::armDeliveryForTest() {
    s_deliveryArmed = true;
    s_isDelivering = false;
    s_showDeliveryBanner = false;
    s_hasDeliveredPresent = false;
    s_deliveredYear = 0;
}

namespace {
struct NpTri3D {
    int16_t x1, y1, x2, y2, x3, y3;
    float zAvg;
    uint16_t color;
};

static NpTri3D s_tierTris[64];
static NpTri3D s_objTris[256];

inline void sortTrisBackToFront(NpTri3D* arr, int count) {
    for (int i = 1; i < count; i++) {
        NpTri3D key = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j].zAvg > key.zAvg) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}
} // namespace

void SantaTracker::drawNorthPoleBase3D(EarthRenderer* renderer, LGFX_Sprite* canvas,
                                       double centerLat, double centerLon, bool isRadarMode) {
    if (!renderer || !canvas || s_phase == SantaPhase::INACTIVE) return;

    // 快速背面半球剔除：当整个北极冰盖与最高雪山均深处于地球背面时直接跳过
    float poleCx = 0.0f, poleCy = 0.0f, poleCz = 0.0f;
    float poleTopX = 0.0f, poleTopY = 0.0f, poleTopZ = 0.0f;
    bool poleVis = renderer->projectUnit3D(0.0f, 0.0f, 1.0f, centerLat, centerLon, poleCx, poleCy, poleCz);
    bool topVis  = renderer->projectUnit3D(0.0f, 0.0f, 1.48f, centerLat, centerLon, poleTopX, poleTopY, poleTopZ);
    float rEarth = (float)renderer->getEarthRadius();
    if (!poleVis && !topVis && poleCz < -0.58f * rEarth && poleTopZ < -0.45f * rEarth) {
        return;
    }

    // 局部北极球面切空间基向量 (正面主视角对准 115°E，随地球 3D 旋转与 IMU 姿态实时变换)
    const float lon0 = 115.0f * (float)DEG_TO_RAD;
    const float cosLon0 = cosf(lon0);
    const float sinLon0 = sinf(lon0);
    // U: 右向 (+u 朝东), V: 前向 (+v 朝 115°E 南向正面, -v 朝北极后方雪山侧), W: 极轴向上 (+Z)
    const float Ux = -sinLon0, Uy =  cosLon0;
    const float Vx =  cosLon0, Vy =  sinLon0;

    auto projectLocal = [&](float u, float v, float h, float& sx, float& sy, float& sz) -> bool {
        float r2 = u * u + v * v;
        float wSurf = (r2 < 0.99f) ? sqrtf(1.0f - r2) : 0.1f;
        float px = u * Ux + v * Vx;
        float py = u * Uy + v * Vy;
        float pz = wSurf + h;
        return renderer->projectUnit3D(px, py, pz, centerLat, centerLon, sx, sy, sz);
    };

    auto pushTri = [&](NpTri3D* buf, int& count, int maxCount,
                       float x1, float y1, float z1, bool v1,
                       float x2, float y2, float z2, bool v2,
                       float x3, float y3, float z3, bool v3,
                       uint16_t col) {
        if (count >= maxCount) return;
        if (!v1 && !v2 && !v3) return;
        int16_t ix1 = (int16_t)lroundf(x1);
        int16_t iy1 = (int16_t)lroundf(y1);
        int16_t ix2 = (int16_t)lroundf(x2);
        int16_t iy2 = (int16_t)lroundf(y2);
        int16_t ix3 = (int16_t)lroundf(x3);
        int16_t iy3 = (int16_t)lroundf(y3);
        // 屏幕外快速包围盒裁剪
        int16_t minX = min(ix1, min(ix2, ix3));
        int16_t maxX = max(ix1, max(ix2, ix3));
        int16_t minY = min(iy1, min(iy2, iy3));
        int16_t maxY = max(iy1, max(iy2, iy3));
        if (maxX < -10 || minX > 250 || maxY < -10 || minY > 145) return;

        buf[count++] = { ix1, iy1, ix2, iy2, ix3, iy3, (z1 + z2 + z3) * 0.333333f, col };
    };

    // 调色板定义 (支持标准全彩 Low-Poly 与雷达夜视模式自适应)
    auto c565 = [&](uint8_t r, uint8_t g, uint8_t b) -> uint16_t {
        if (isRadarMode) {
            uint8_t lum = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
            // 在雷达模式下保留鲜明圣诞红点缀，其余转化为青绿战术全息色调
            if (r > 180 && g < 60 && b < 60) {
                return canvas->color565(255, 45, 45);
            }
            return canvas->color565((uint8_t)(lum * 0.25f), (uint8_t)(lum * 0.88f), (uint8_t)(lum * 0.65f));
        }
        return canvas->color565(r, g, b);
    };

    uint16_t colSnowTop1     = c565(228, 236, 246);
    uint16_t colSnowTop2     = c565(245, 250, 255);
    uint16_t colCliffBright  = c565(205, 218, 232);
    uint16_t colCliffMid     = c565(172, 188, 206);
    uint16_t colCliffShadow  = c565(138, 155, 175);
    uint16_t colSnowRidge    = c565(250, 253, 255);

    // =========================================================================
    // STAGE 1A: 第一层外围 16 边形星芒状 3D 冰盖 (贴合球面曲率 + 垂直立体冰崖)
    // =========================================================================
    static const float kAngles16[16] = {
        0.0f, 22.5f, 45.0f, 67.5f, 90.0f, 112.5f, 135.0f, 157.5f,
        180.0f, 202.5f, 225.0f, 247.5f, 270.0f, 292.5f, 315.0f, 337.5f
    };
    // 交错凸出的冰川星芒尖角与内凹海湾，复刻参考图的低多边形几何轮廓
    static const float kRadii16[16] = {
        0.44f, 0.33f, 0.46f, 0.34f, 0.43f, 0.33f, 0.45f, 0.34f,
        0.43f, 0.32f, 0.41f, 0.31f, 0.42f, 0.31f, 0.41f, 0.33f
    };
    const float h1 = 0.072f;

    float bx1[16], by1[16], bz1[16];
    float tx1[16], ty1[16], tz1[16];
    bool  bv1[16], tv1[16];

    for (int i = 0; i < 16; i++) {
        float rad = kAngles16[i] * (float)DEG_TO_RAD;
        float u = kRadii16[i] * sinf(rad);
        float v = kRadii16[i] * cosf(rad);
        bv1[i] = projectLocal(u, v, 0.0f, bx1[i], by1[i], bz1[i]);
        tv1[i] = projectLocal(u, v, h1,   tx1[i], ty1[i], tz1[i]);
    }

    float cx1, cy1, cz1;
    bool cv1 = projectLocal(0.0f, 0.0f, h1, cx1, cy1, cz1);

    int tier1Count = 0;
    for (int i = 0; i < 16; i++) {
        int next = (i + 1) & 15;
        // 根据法线朝向赋予低多边形冰崖明暗分面色彩
        uint16_t cliffCol = (i <= 2 || i >= 14) ? colCliffBright :
                            (i <= 5 || i >= 11) ? colCliffMid : colCliffShadow;
        // 冰崖立面 (2 个三角形构成垂直四边形)
        pushTri(s_tierTris, tier1Count, 64,
                bx1[i], by1[i], bz1[i], bv1[i],
                bx1[next], by1[next], bz1[next], bv1[next],
                tx1[next], ty1[next], tz1[next], tv1[next], cliffCol);
        pushTri(s_tierTris, tier1Count, 64,
                bx1[i], by1[i], bz1[i], bv1[i],
                tx1[next], ty1[next], tz1[next], tv1[next],
                tx1[i], ty1[i], tz1[i], tv1[i], cliffCol);
        // 冰盖顶面扇形三角面片 (略微交替色调体现 Low-Poly 晶面感)
        uint16_t topCol = (i & 1) ? colSnowTop1 : c565(220, 230, 242);
        pushTri(s_tierTris, tier1Count, 64,
                cx1, cy1, cz1, cv1,
                tx1[i], ty1[i], tz1[i], tv1[i],
                tx1[next], ty1[next], tz1[next], tv1[next], topCol);
    }

    sortTrisBackToFront(s_tierTris, tier1Count);
    for (int i = 0; i < tier1Count; i++) {
        const auto& t = s_tierTris[i];
        canvas->fillTriangle(t.x1, t.y1, t.x2, t.y2, t.x3, t.y3, t.color);
    }
    // 勾勒第一层冰崖顶部高光倒角棱线，强化星芒折角立体感
    for (int i = 0; i < 16; i++) {
        int next = (i + 1) & 15;
        if (tv1[i] && tv1[next]) {
            canvas->drawLine((int)tx1[i], (int)ty1[i], (int)tx1[next], (int)ty1[next], colSnowRidge);
        }
    }

    // =========================================================================
    // STAGE 1B: 第二层核心抬升雪台 (12 边形高台，承托北极村落建筑群)
    // =========================================================================
    static const float kRadii12[12] = {
        0.27f, 0.24f, 0.28f, 0.25f, 0.28f, 0.24f,
        0.25f, 0.23f, 0.26f, 0.24f, 0.28f, 0.24f
    };
    const float h2 = 0.130f;

    float bx2[12], by2[12], bz2[12];
    float tx2[12], ty2[12], tz2[12];
    bool  bv2[12], tv2[12];

    for (int i = 0; i < 12; i++) {
        float rad = (i * 30.0f) * (float)DEG_TO_RAD;
        float u = kRadii12[i] * sinf(rad);
        float v = kRadii12[i] * cosf(rad);
        bv2[i] = projectLocal(u, v, h1, bx2[i], by2[i], bz2[i]);
        tv2[i] = projectLocal(u, v, h2, tx2[i], ty2[i], tz2[i]);
    }

    float cx2, cy2, cz2;
    bool cv2 = projectLocal(0.0f, 0.0f, h2, cx2, cy2, cz2);

    int tier2Count = 0;
    for (int i = 0; i < 12; i++) {
        int next = (i + 1) % 12;
        uint16_t stepCol = (i <= 2 || i >= 10) ? c565(212, 224, 238) :
                           (i <= 4 || i >= 8)  ? c565(182, 196, 214) : c565(150, 166, 185);
        pushTri(s_tierTris, tier2Count, 64,
                bx2[i], by2[i], bz2[i], bv2[i],
                bx2[next], by2[next], bz2[next], bv2[next],
                tx2[next], ty2[next], tz2[next], tv2[next], stepCol);
        pushTri(s_tierTris, tier2Count, 64,
                bx2[i], by2[i], bz2[i], bv2[i],
                tx2[next], ty2[next], tz2[next], tv2[next],
                tx2[i], ty2[i], tz2[i], tv2[i], stepCol);

        uint16_t topCol2 = (i & 1) ? colSnowTop2 : c565(238, 245, 252);
        pushTri(s_tierTris, tier2Count, 64,
                cx2, cy2, cz2, cv2,
                tx2[i], ty2[i], tz2[i], tv2[i],
                tx2[next], ty2[next], tz2[next], tv2[next], topCol2);
    }

    sortTrisBackToFront(s_tierTris, tier2Count);
    for (int i = 0; i < tier2Count; i++) {
        const auto& t = s_tierTris[i];
        canvas->fillTriangle(t.x1, t.y1, t.x2, t.y2, t.x3, t.y3, t.color);
    }
    for (int i = 0; i < 12; i++) {
        int next = (i + 1) % 12;
        if (tv2[i] && tv2[next]) {
            canvas->drawLine((int)tx2[i], (int)ty2[i], (int)tx2[next], (int)ty2[next], colSnowRidge);
        }
    }

    // =========================================================================
    // STAGE 2: 地面 3D 建筑群、后方立体雪山、北极信标柱与绿松树 (统一画家算法深度排序)
    // =========================================================================
    int objCount = 0;

    auto addQuad3D = [&](float u1, float v1, float z1,
                         float u2, float v2, float z2,
                         float u3, float v3, float z3,
                         float u4, float v4, float z4,
                         uint16_t col) {
        float x1, y1, oz1, x2, y2, oz2, x3, y3, oz3, x4, y4, oz4;
        bool vis1 = projectLocal(u1, v1, z1, x1, y1, oz1);
        bool vis2 = projectLocal(u2, v2, z2, x2, y2, oz2);
        bool vis3 = projectLocal(u3, v3, z3, x3, y3, oz3);
        bool vis4 = projectLocal(u4, v4, z4, x4, y4, oz4);
        pushTri(s_objTris, objCount, 256, x1, y1, oz1, vis1, x2, y2, oz2, vis2, x3, y3, oz3, vis3, col);
        pushTri(s_objTris, objCount, 256, x1, y1, oz1, vis1, x3, y3, oz3, vis3, x4, y4, oz4, vis4, col);
    };

    auto addTri3D = [&](float u1, float v1, float z1,
                        float u2, float v2, float z2,
                        float u3, float v3, float z3,
                        uint16_t col) {
        float x1, y1, oz1, x2, y2, oz2, x3, y3, oz3;
        bool vis1 = projectLocal(u1, v1, z1, x1, y1, oz1);
        bool vis2 = projectLocal(u2, v2, z2, x2, y2, oz2);
        bool vis3 = projectLocal(u3, v3, z3, x3, y3, oz3);
        pushTri(s_objTris, objCount, 256, x1, y1, oz1, vis1, x2, y2, oz2, vis2, x3, y3, oz3, vis3, col);
    };

    // --- 1. 后方 5 座 + 侧翼 2 座低多边形 3D 险峻雪山群 (明暗双色立体晶面) ---
    uint16_t colMtnLit    = c565(248, 252, 255);
    uint16_t colMtnMid    = c565(212, 224, 238);
    uint16_t colMtnShade  = c565(162, 178, 198);
    uint16_t colMtnBack   = c565(132, 148, 168);

    auto addMountain = [&](float cu, float cv, float baseR, float baseH, float peakH) {
        // 四棱锥底面 4 顶点：前(F)、右(R)、后(B)、左(L)
        float fu = cu + baseR * 0.15f, fv = cv + baseR * 0.85f;
        float ru = cu + baseR * 0.95f, rv = cv - baseR * 0.10f;
        float bu = cu - baseR * 0.10f, bv = cv - baseR * 0.95f;
        float lu = cu - baseR * 0.95f, lv = cv + baseR * 0.10f;
        // 左前受光亮面、右前背光阴影面、右后深色面、左后次亮面
        addTri3D(lu, lv, baseH, fu, fv, baseH, cu, cv, peakH, colMtnLit);
        addTri3D(fu, fv, baseH, ru, rv, baseH, cu, cv, peakH, colMtnShade);
        addTri3D(ru, rv, baseH, bu, bv, baseH, cu, cv, peakH, colMtnBack);
        addTri3D(bu, bv, baseH, lu, lv, baseH, cu, cv, peakH, colMtnMid);
    };

    // 中央最高主峰与左右错落群峰 (位于 v < 0 北极村落背景侧)
    addMountain(-0.24f, -0.10f, 0.115f, h1, 0.37f); // 左翼雪峰
    addMountain(-0.14f, -0.16f, 0.130f, h1, 0.43f); // 左中高峰
    addMountain(-0.01f, -0.19f, 0.145f, h1, 0.49f); // 中央第一主峰 (最高)
    addMountain( 0.13f, -0.17f, 0.135f, h1, 0.44f); // 右中高峰
    addMountain( 0.24f, -0.11f, 0.115f, h1, 0.38f); // 右翼雪峰
    addMountain(-0.29f, -0.01f, 0.085f, h1, 0.26f); // 左侧远景护山
    addMountain( 0.29f, -0.02f, 0.085f, h1, 0.25f); // 右侧远景护山

    // --- 2. 3D 红顶木屋构建器 (支持任意旋转角、双坡出檐红屋顶、发光门窗与可选烟囱) ---
    uint16_t colWallFront = c565(238, 210, 170);
    uint16_t colWallSide  = c565(198, 168, 128);
    uint16_t colWallBack  = c565(172, 142, 105);
    uint16_t colGable     = c565(226, 196, 154);
    uint16_t colRoofLit   = c565(238, 28, 36);
    uint16_t colRoofShade = c565(188, 16, 24);
    uint16_t colDoorGlow  = c565(255, 252, 220);
    uint16_t colWinGlow   = c565(255, 238, 170);

    auto addHouse = [&](float cu, float cv, float baseH,
                        float halfW, float halfD, float wallH, float roofH,
                        float yawDeg, bool hasChimney, bool hasSideWin) {
        float yaw = yawDeg * (float)DEG_TO_RAD;
        float cY = cosf(yaw), sY = sinf(yaw);
        auto rotU = [&](float lx, float ly) { return cu + lx * cY - ly * sY; };
        auto rotV = [&](float lx, float ly) { return cv + lx * sY + ly * cY; };

        float z0 = baseH;
        float z1 = baseH + wallH;
        float z2 = baseH + roofH;

        // 墙体四角局部坐标: FL(-halfW, +halfD), FR(+halfW, +halfD), BR(+halfW, -halfD), BL(-halfW, -halfD)
        float uFL = rotU(-halfW,  halfD), vFL = rotV(-halfW,  halfD);
        float uFR = rotU( halfW,  halfD), vFR = rotV( halfW,  halfD);
        float uBR = rotU( halfW, -halfD), vBR = rotV( halfW, -halfD);
        float uBL = rotU(-halfW, -halfD), vBL = rotV(-halfW, -halfD);

        // 四面墙体
        addQuad3D(uFL, vFL, z0, uFR, vFR, z0, uFR, vFR, z1, uFL, vFL, z1, colWallFront);
        addQuad3D(uFR, vFR, z0, uBR, vBR, z0, uBR, vBR, z1, uFR, vFR, z1, colWallSide);
        addQuad3D(uBR, vBR, z0, uBL, vBL, z0, uBL, vBL, z1, uBR, vBR, z1, colWallBack);
        addQuad3D(uBL, vBL, z0, uFL, vFL, z0, uFL, vFL, z1, uBL, vBL, z1, colWallSide);

        // 前后三角形山墙 (Gables)
        float uRidgeF = rotU(0.0f,  halfD * 1.05f), vRidgeF = rotV(0.0f,  halfD * 1.05f);
        float uRidgeB = rotU(0.0f, -halfD * 1.05f), vRidgeB = rotV(0.0f, -halfD * 1.05f);
        addTri3D(uFL, vFL, z1, uFR, vFR, z1, uRidgeF, vRidgeF, z2, colGable);
        addTri3D(uBR, vBR, z1, uBL, vBL, z1, uRidgeB, vRidgeB, z2, colWallBack);

        // 双坡鲜红屋顶 (带外挑屋檐 Overhang)
        float rw = halfW * 1.18f;
        float rd = halfD * 1.12f;
        float ez = z1 - wallH * 0.08f;
        float uRFL = rotU(-rw,  rd), vRFL = rotV(-rw,  rd);
        float uRFR = rotU( rw,  rd), vRFR = rotV( rw,  rd);
        float uRBR = rotU( rw, -rd), vRBR = rotV( rw, -rd);
        float uRBL = rotU(-rw, -rd), vRBL = rotV(-rw, -rd);

        addQuad3D(uRFL, vRFL, ez, uRidgeF, vRidgeF, z2, uRidgeB, vRidgeB, z2, uRBL, vRBL, ez, colRoofLit);
        addQuad3D(uRidgeF, vRidgeF, z2, uRFR, vRFR, ez, uRBR, vRBR, ez, uRidgeB, vRidgeB, z2, colRoofShade);

        // 正面发光暖白大门 (略微前移 0.006f 确保排序位于前墙正前方)
        float dw = halfW * 0.36f;
        float dh = wallH * 0.68f;
        float dy = halfD + 0.006f;
        addQuad3D(rotU(-dw, dy), rotV(-dw, dy), z0,
                  rotU( dw, dy), rotV( dw, dy), z0,
                  rotU( dw, dy), rotV( dw, dy), z0 + dh,
                  rotU(-dw, dy), rotV(-dw, dy), z0 + dh, colDoorGlow);

        // 侧面暖光窗户
        if (hasSideWin) {
            float wx = -halfW - 0.006f;
            float wy1 = -halfD * 0.25f, wy2 = halfD * 0.35f;
            float wz1 = z0 + wallH * 0.30f, wz2 = z0 + wallH * 0.72f;
            addQuad3D(rotU(wx, wy1), rotV(wx, wy1), wz1,
                      rotU(wx, wy2), rotV(wx, wy2), wz1,
                      rotU(wx, wy2), rotV(wx, wy2), wz2,
                      rotU(wx, wy1), rotV(wx, wy1), wz2, colWinGlow);
        }

        // 右侧大工坊专属红色立体烟囱
        if (hasChimney) {
            float cx0 = halfW * 0.45f, cx1_c = halfW * 0.82f;
            float cy0 = -halfD * 0.25f, cy1_c = halfD * 0.20f;
            float cz0 = z1 + (roofH - wallH) * 0.25f;
            float cz1 = z2 + (roofH - wallH) * 0.15f;
            addQuad3D(rotU(cx0, cy1_c), rotV(cx0, cy1_c), cz0,
                      rotU(cx1_c, cy1_c), rotV(cx1_c, cy1_c), cz0,
                      rotU(cx1_c, cy1_c), rotV(cx1_c, cy1_c), cz1,
                      rotU(cx0, cy1_c), rotV(cx0, cy1_c), cz1, colRoofLit);
            addQuad3D(rotU(cx1_c, cy1_c), rotV(cx1_c, cy1_c), cz0,
                      rotU(cx1_c, cy0), rotV(cx1_c, cy0), cz0,
                      rotU(cx1_c, cy0), rotV(cx1_c, cy0), cz1,
                      rotU(cx1_c, cy1_c), rotV(cx1_c, cy1_c), cz1, colRoofShade);
        }
    };

    // 左右两座北极主工坊大木屋 (复刻参考图八字微倾布局)
    addHouse(-0.115f, -0.010f, h2, 0.062f, 0.052f, 0.095f, 0.195f,  16.0f, false, true);
    addHouse( 0.118f, -0.008f, h2, 0.068f, 0.055f, 0.105f, 0.215f, -15.0f, true,  false);

    // 前方三座并排迷你精灵红顶小屋 (位于右主工坊前方雪台)
    addHouse( 0.038f, 0.082f, h2, 0.025f, 0.024f, 0.042f, 0.088f,  -4.0f, false, false);
    addHouse( 0.098f, 0.078f, h2, 0.025f, 0.024f, 0.042f, 0.088f,  -8.0f, false, false);
    addHouse( 0.158f, 0.065f, h2, 0.025f, 0.024f, 0.042f, 0.088f, -14.0f, false, false);

    // --- 3. 中央标志性红白条纹北极信标柱 (Candy-Cane Pole) + 顶部立体红球 ---
    {
        const float pu = -0.005f, pv = 0.015f;
        const float poleH = 0.165f;
        const int kStripes = 5;
        uint16_t colCandyRed   = c565(235, 25, 35);
        uint16_t colCandyWhite = c565(250, 252, 255);

        for (int s = 0; s < kStripes; s++) {
            float t0 = (float)s / (float)kStripes;
            float t1 = (float)(s + 1) / (float)kStripes;
            float zb = h2 + t0 * poleH;
            float zt = h2 + t1 * poleH;
            float rb = 0.022f * (1.0f - 0.22f * t0);
            float rt = 0.022f * (1.0f - 0.22f * t1);
            uint16_t sCol = (s & 1) ? colCandyWhite : colCandyRed;

            // 四棱柱分段 (前、右、后、左四面，确保 360° 环绕与顶视均有立体厚度)
            addQuad3D(pu - rb, pv + rb, zb, pu + rb, pv + rb, zb, pu + rt, pv + rt, zt, pu - rt, pv + rt, zt, sCol);
            addQuad3D(pu + rb, pv + rb, zb, pu + rb, pv - rb, zb, pu + rt, pv - rt, zt, pu + rt, pv + rt, zt, sCol);
            addQuad3D(pu + rb, pv - rb, zb, pu - rb, pv - rb, zb, pu - rt, pv - rt, zt, pu + rt, pv - rt, zt, sCol);
            addQuad3D(pu - rb, pv - rb, zb, pu - rb, pv + rb, zb, pu - rt, pv + rt, zt, pu - rt, pv - rt, zt, sCol);
        }

        // 柱顶 3D 八面体红球 (Octahedron Sphere)
        float ballCenterZ = h2 + poleH + 0.024f;
        float br = 0.032f;
        float bBotZ = ballCenterZ - br;
        float bTopZ = ballCenterZ + br;
        uint16_t colBallLit   = c565(255, 55, 65);
        uint16_t colBallShade = c565(200, 15, 25);

        // 上半球 4 面
        addTri3D(pu - br, pv, ballCenterZ, pu, pv + br, ballCenterZ, pu, pv, bTopZ, colBallLit);
        addTri3D(pu, pv + br, ballCenterZ, pu + br, pv, ballCenterZ, pu, pv, bTopZ, colBallShade);
        addTri3D(pu + br, pv, ballCenterZ, pu, pv - br, ballCenterZ, pu, pv, bTopZ, colBallShade);
        addTri3D(pu, pv - br, ballCenterZ, pu - br, pv, ballCenterZ, pu, pv, bTopZ, colBallLit);
        // 下半球 4 面
        addTri3D(pu, pv + br, ballCenterZ, pu - br, pv, ballCenterZ, pu, pv, bBotZ, colBallLit);
        addTri3D(pu + br, pv, ballCenterZ, pu, pv + br, ballCenterZ, pu, pv, bBotZ, colBallShade);
        addTri3D(pu, pv - br, ballCenterZ, pu + br, pv, ballCenterZ, pu, pv, bBotZ, colBallShade);
        addTri3D(pu - br, pv, ballCenterZ, pu, pv - br, ballCenterZ, pu, pv, bBotZ, colBallLit);
    }

    // --- 4. 雪坡散落的 7 棵低多边形 3D 翠绿松树 (四棱锥明暗分面) ---
    uint16_t colTreeLit   = c565(58, 142, 92);
    uint16_t colTreeShade = c565(34, 96, 60);
    uint16_t colTreeBack  = c565(26, 76, 48);

    auto addPineTree = [&](float tu, float tv, float baseH, float tr, float th) {
        float zTop = baseH + th;
        addTri3D(tu - tr, tv, baseH, tu, tv + tr, baseH, tu, tv, zTop, colTreeLit);
        addTri3D(tu, tv + tr, baseH, tu + tr, tv, baseH, tu, tv, zTop, colTreeShade);
        addTri3D(tu + tr, tv, baseH, tu, tv - tr, baseH, tu, tv, zTop, colTreeBack);
        addTri3D(tu, tv - tr, baseH, tu - tr, tv, baseH, tu, tv, zTop, colTreeLit);
    };

    // 前左、前中、左后、右前、右翼等雪阶松树分布 (严格对应参考图松树点位)
    addPineTree(-0.23f,  0.19f, h1, 0.032f, 0.105f); // 左前下层冰阶松树
    addPineTree(-0.08f,  0.12f, h2, 0.030f, 0.100f); // 左中上层雪台松树
    addPineTree(-0.22f,  0.04f, h2, 0.028f, 0.095f); // 左侧雪台松树
    addPineTree( 0.23f,  0.05f, h2, 0.028f, 0.092f); // 右侧上层雪台松树
    addPineTree( 0.25f,  0.17f, h1, 0.032f, 0.105f); // 右前下层冰阶松树
    addPineTree( 0.29f, -0.02f, h1, 0.026f, 0.085f); // 右后侧翼松树
    addPineTree(-0.16f, -0.22f, h1, 0.028f, 0.090f); // 后侧雪谷松树

    // 统一按相机深度由远及近排序并绘制所有 3D 场景面片
    sortTrisBackToFront(s_objTris, objCount);
    for (int i = 0; i < objCount; i++) {
        const auto& t = s_objTris[i];
        canvas->fillTriangle(t.x1, t.y1, t.x2, t.y2, t.x3, t.y3, t.color);
    }
}

void SantaTracker::drawOnGlobe(EarthRenderer* renderer, LGFX_Sprite* canvas,
                               double centerLat, double centerLon,
                               double userLat, double userLon,
                               bool isSatViewMode, bool isRadarMode) {
    if (!renderer || !canvas || s_phase == SantaPhase::INACTIVE) return;

    uint32_t nowMs = millis();

    // 1. 北极母港基地信标脉冲与状态文字 (3D 冰雪层与建筑群已在 EarthRenderer::drawEarth 中完成 3D 渲染)
    float poleTopX = 0.0f, poleTopY = 0.0f, poleTopZ = 0.0f;
    if (renderer->projectUnit3D(0.0f, 0.0f, 1.32f, centerLat, centerLon, poleTopX, poleTopY, poleTopZ)) {
        int nx = (int)lroundf(poleTopX);
        int ny = (int)lroundf(poleTopY);

        // 北极信标柱顶红球高光点与预热期脉冲光环
        if (s_phase == SantaPhase::PREPARATION) {
            uint32_t beaconT = nowMs % 1500;
            float bProg = (float)beaconT / 1500.0f;
            int rRing = 3 + (int)(bProg * 12.0f);
            uint8_t aRing = (uint8_t)(255 * (1.0f - bProg));
            if (aRing > 10) {
                canvas->drawCircle(nx, ny, rRing, canvas->color565(aRing, (uint8_t)(aRing * 0.85f), 0));
            }
        }
        canvas->drawPixel(nx, ny, TFT_WHITE);

        // 标注多语言文字：向右偏移避开 3D 冰雪层与红顶工坊，Sat View 近景观察时不绘制悬浮文字以免遮挡 3D 建筑细节
        if (!isSatViewMode) {
            int labelX = nx + (int)(18.0f * renderer->getZoom());
            int labelY = ny - 6;
            canvas->setTextDatum(top_left);
            canvas->setTextColor((s_phase == SantaPhase::MISSION_COMPLETE) ? canvas->color565(0, 255, 200) : canvas->color565(255, 215, 0));
            canvas->drawString(I18N::get(TXT_SANTA_NORTH_POLE_BASE), labelX, labelY);
            canvas->setTextColor(canvas->color565(180, 220, 255));
            if (s_phase == SantaPhase::PREPARATION) {
                canvas->drawString(I18N::get(TXT_SANTA_STATUS_PREP), labelX, labelY + 14);
            } else if (s_phase == SantaPhase::MISSION_ACTIVE) {
                canvas->drawString(I18N::get(TXT_SANTA_STATUS_FLYING), labelX, labelY + 14);
            } else {
                canvas->drawString(I18N::get(TXT_SANTA_STATUS_RESTING), labelX, labelY + 14);
            }
        }
    }

    // 每次时间切入 12 月时在屏幕顶部浮现无线电通告横幅 (显示 5.5 秒)
    static uint8_t s_lastSeenMonth = 0;
    static uint32_t s_prepBannerStart = 0;
    if (s_simMonth == 12 && s_lastSeenMonth != 12) {
        s_prepBannerStart = nowMs;
    }
    s_lastSeenMonth = s_simMonth;

    if (s_prepBannerStart > 0 && (nowMs - s_prepBannerStart < 5500)) {
        canvas->fillRect(0, 0, 240, 15, canvas->color565(20, 35, 25));
        canvas->drawFastHLine(0, 14, 240, canvas->color565(255, 215, 0));
        canvas->setTextDatum(middle_center);
        canvas->setTextColor(canvas->color565(255, 215, 0));
        canvas->drawString(I18N::get(TXT_SANTA_PREP_TITLE), 120, 7);
    }

    // 非活跃飞行期直接返回
    if (s_phase != SantaPhase::MISSION_ACTIVE) return;

    // 2. 环球雪橇飞行与护航战机伴飞 (12月24日 ~ 25日)
    int sx = -1, sy = -1;
    bool visible = renderer->projectOrthographic(s_telemetry.lat, s_telemetry.lon, s_telemetry.altKm, centerLat, centerLon, sx, sy);
    s_telemetry.isVisible = visible;
    s_telemetry.screenX = sx;
    s_telemetry.screenY = sy;

    if (visible && sx >= -30 && sx <= canvas->width() + 30 && sy >= -30 && sy <= canvas->height() + 30) {
        // 计算航向单位矢量与侧向垂直矢量
        float headingRad = s_telemetry.headingDeg * DEG_TO_RAD;
        float fwdX = sinf(headingRad);
        float fwdY = -cosf(headingRad);
        float rgtX = -fwdY;
        float rgtY = fwdX;

        // (1) 金色与彩虹星尘尾迹 (Stardust Trail, 向后流光)
        for (int p = 1; p <= 7; p++) {
            int tx = sx - (int)(fwdX * p * 3.5f) + ((nowMs / 70 + p) % 3 - 1);
            int ty = sy - (int)(fwdY * p * 3.5f) + ((nowMs / 90 + p * 2) % 3 - 1);
            uint16_t dustCol = (p <= 2) ? canvas->color565(255, 255, 200) :
                               (p <= 4) ? canvas->color565(255, 215, 0) :
                                          canvas->color565(255, 140, 50);
            canvas->drawPixel(tx, ty, dustCol);
            if (p <= 3) canvas->drawPixel(tx + 1, ty, canvas->color565(255, 230, 100));
        }

        // (2) NORAD 军机护航编队 (双架喷气僚机，在雪橇后方左右两翼伴飞)
        auto drawEscortJet = [&](int jx, int jy, bool isLeft) {
            // 引擎喷气白色双尾流
            int jetTailX = jx - (int)(fwdX * 6.0f);
            int jetTailY = jy - (int)(fwdY * 6.0f);
            canvas->drawLine(jx, jy, jetTailX, jetTailY, canvas->color565(210, 230, 250));

            // 三角翼空优隐身战斗机身
            uint16_t colJet = canvas->color565(160, 175, 190);
            uint16_t colCanopy = canvas->color565(40, 90, 140);
            int jNoseX = jx + (int)(fwdX * 5.0f);
            int jNoseY = jy + (int)(fwdY * 5.0f);
            int leftWingX = jx - (int)(fwdX * 2.0f) - (int)(rgtX * 4.0f);
            int leftWingY = jy - (int)(fwdY * 2.0f) - (int)(rgtY * 4.0f);
            int rightWingX = jx - (int)(fwdX * 2.0f) + (int)(rgtX * 4.0f);
            int rightWingY = jy - (int)(fwdY * 2.0f) + (int)(rgtY * 4.0f);

            canvas->fillTriangle(jNoseX, jNoseY, leftWingX, leftWingY, rightWingX, rightWingY, colJet);
            canvas->drawPixel(jx, jy, colCanopy);

            // 翼尖防撞航行灯 (左红右绿高频闪烁)
            uint8_t navBlink = (nowMs / 220) % 2;
            if (navBlink) {
                canvas->drawPixel(leftWingX, leftWingY, TFT_RED);
                canvas->drawPixel(rightWingX, rightWingY, TFT_GREEN);
            }
        };

        // 左右僚机位置 (拉开间距，斜后方 28px，左右偏移 24px，避免遮挡大尺寸精美雪橇本体)
        int jetLeftX = sx - (int)(fwdX * 28.0f) - (int)(rgtX * 24.0f);
        int jetLeftY = sy - (int)(fwdY * 28.0f) - (int)(rgtY * 24.0f);
        int jetRightX = sx - (int)(fwdX * 28.0f) + (int)(rgtX * 24.0f);
        int jetRightY = sy - (int)(fwdY * 28.0f) + (int)(rgtY * 24.0f);
        drawEscortJet(jetLeftX, jetLeftY, true);
        drawEscortJet(jetRightX, jetRightY, false);

        // (3) 精致像素艺术：驯鹿拉雪橇圣诞老人高精度位图渲染 (56x28, 极速 Chroma-Key 逐行绘制)
        int dir = (fwdX >= -0.1f) ? 1 : -1; // 飞行水平朝向 (1: 朝右飞, -1: 朝左飞)

        // 精确锚定原点：以驾驶席的圣诞老人身体中心对齐 sx, sy
        int spriteTopLeftX = (dir > 0) ? (sx - SANTA_ANCHOR_X) : (sx - (SANTA_SPRITE_W - 1 - SANTA_ANCHOR_X));
        int spriteTopLeftY = sy - SANTA_ANCHOR_Y;

        // 鲁道夫红鼻子精确屏幕像素定位 (供雷达瞄准与追焦方块锁定)
        int noseX = (dir > 0) ? (sx + RUDOLPH_NOSE_OFFSET_X) : (sx - RUDOLPH_NOSE_OFFSET_X);
        int noseY = sy + RUDOLPH_NOSE_OFFSET_Y;
        s_rudolphScreenX = noseX;
        s_rudolphScreenY = noseY;

        // 极速高效绘制 56x28 精致位图 (带屏幕边界安全快速裁剪与水平镜像自适应)
        int scrW = canvas->width();
        int scrH = canvas->height();

        for (int row = 0; row < SANTA_SPRITE_H; row++) {
            int py = spriteTopLeftY + row;
            if (py < 0 || py >= scrH) continue;

            const uint16_t* pRow = &SANTA_SPRITE_56x28[row * SANTA_SPRITE_W];

            for (int col = 0; col < SANTA_SPRITE_W; col++) {
                int px = (dir > 0) ? (spriteTopLeftX + col) : (spriteTopLeftX + (SANTA_SPRITE_W - 1 - col));
                uint16_t c = pRow[col];

                if (px >= 0 && px < scrW && c != 0x0000) {
                    canvas->drawPixel(px, py, c);
                }
            }
        }

        // 鲁道夫大红鼻子中心高光与呼吸光晕 (Rudolph Shiny Red Nose Pulse)
        uint8_t noseBlink = (nowMs / 140) % 2;
        canvas->fillCircle(noseX, noseY, 2, canvas->color565(255, 25, 25));
        canvas->drawPixel(noseX, noseY, TFT_WHITE);
        if (noseBlink) {
            canvas->drawPixel(noseX - 2, noseY, canvas->color565(255, 120, 120));
            canvas->drawPixel(noseX + 2, noseY, canvas->color565(255, 120, 120));
            canvas->drawPixel(noseX, noseY - 2, canvas->color565(255, 120, 120));
            canvas->drawPixel(noseX, noseY + 2, canvas->color565(255, 120, 120));
        }

        // (4) 目标标识文字：放置在驯鹿正前方安全距离，彻底避免遮挡雪橇、驯鹿与斜后方的护航军机
        int textX = (dir > 0) ? (noseX + 6) : (noseX - 6);
        int textY = noseY - 4;
        canvas->setTextDatum((dir > 0) ? top_left : top_right);
        canvas->setTextColor(canvas->color565(255, 80, 80));
        canvas->drawString("SNT-CLS", textX, textY);
    }

    // 3. 礼物投递伞降动画与地表永久留存 (用户未重启前礼物永久留存地表)
    if (s_hasDeliveredPresent && s_deliveredUserLat <= 90.0) {
        int ux, uy;
        if (renderer->projectOrthographic(s_deliveredUserLat, s_deliveredUserLon, 0.0, centerLat, centerLon, ux, uy)) {
            if (s_isDelivering) {
                float prog = getDeliveryProgress(); // 0.0 ~ 1.0

                // 礼物下落起始点与终点插值
                int startX = (sx > 0 && visible) ? sx : ux;
                int startY = (sy > 0 && visible) ? sy : (uy - 55);
                int curGiftX = startX + (int)((ux - startX) * prog);
                int curGiftY = startY + (int)((uy - startY) * prog);

                // 白色与红条纹大号降落伞 (Parachute, 半径 6px 饱满半圆)
                if (prog < 0.92f) {
                    canvas->fillCircle(curGiftX, curGiftY - 8, 6, TFT_WHITE);
                    canvas->fillCircle(curGiftX, curGiftY - 7, 5, canvas->color565(220, 220, 220));
                    canvas->drawFastHLine(curGiftX - 6, curGiftY - 8, 13, canvas->color565(255, 50, 50));
                    // 4 根细吊索
                    canvas->drawLine(curGiftX - 5, curGiftY - 7, curGiftX - 2, curGiftY - 2, canvas->color565(180, 180, 180));
                    canvas->drawLine(curGiftX + 5, curGiftY - 7, curGiftX + 2, curGiftY - 2, canvas->color565(180, 180, 180));
                    canvas->drawLine(curGiftX - 2, curGiftY - 6, curGiftX - 1, curGiftY - 2, canvas->color565(180, 180, 180));
                    canvas->drawLine(curGiftX + 2, curGiftY - 6, curGiftX + 1, curGiftY - 2, canvas->color565(180, 180, 180));
                }

                // 大号红色礼物盒 + 金色缎带十字结 (Gift Box, 7x7 像素)
                canvas->fillRect(curGiftX - 3, curGiftY - 2, 7, 7, canvas->color565(230, 30, 30));
                canvas->drawFastHLine(curGiftX - 3, curGiftY + 1, 7, canvas->color565(255, 215, 0));
                canvas->drawFastVLine(curGiftX, curGiftY - 2, 7, canvas->color565(255, 215, 0));
                canvas->drawPixel(curGiftX, curGiftY - 3, canvas->color565(255, 230, 100)); // 顶部蝴蝶结

                // 着陆时在用户地表激发出礼花光环
                if (prog >= 0.75f) {
                    float landProg = (prog - 0.75f) / 0.25f;
                    int rLand = 3 + (int)(landProg * 18.0f);
                    uint8_t aLand = (uint8_t)(255 * (1.0f - landProg));
                    canvas->drawCircle(ux, uy, rLand, canvas->color565(aLand, aLand, 0));
                    canvas->drawCircle(ux, uy, rLand / 2, canvas->color565(0, aLand, aLand));
                }
            } else {
                // 动画已结束：礼物永久留在用户地面位置 (直到设备重启)
                canvas->fillRect(ux - 3, uy - 3, 7, 7, canvas->color565(230, 30, 30));
                canvas->drawFastHLine(ux - 3, uy, 7, canvas->color565(255, 215, 0));
                canvas->drawFastVLine(ux, uy - 3, 7, canvas->color565(255, 215, 0));
                canvas->drawPixel(ux, uy - 4, canvas->color565(255, 230, 100)); // 顶部蝴蝶结
                // 礼物盒周围带有微弱金色节日星光点缀
                if (((nowMs / 600) % 2) == 0) {
                    canvas->drawPixel(ux - 5, uy - 3, canvas->color565(255, 230, 120));
                    canvas->drawPixel(ux + 5, uy + 1, canvas->color565(255, 230, 120));
                }
            }
        }
    }

    // 4. 屏幕顶部投递确认庆贺横幅 (按任意键后消失，不自动消失)
    if (s_showDeliveryBanner) {
        canvas->fillRect(0, 0, 240, 16, canvas->color565(160, 20, 20));
        canvas->drawFastHLine(0, 15, 240, canvas->color565(255, 215, 0));
        canvas->setTextDatum(middle_center);
        canvas->setTextColor(TFT_WHITE);
        canvas->drawString(I18N::get(TXT_SANTA_DELIVERY), 120, 8);
    }
}

void SantaTracker::drawRadarOverlay(LGFX_Sprite* canvas, int centerX, int centerY, int radius, uint32_t nowMs) {
    if (!canvas || radius <= 10) return;

    // 1. 同心雷达测距环 (Range Rings)
    uint16_t colGrid = canvas->color565(0, 70, 20);
    canvas->drawCircle(centerX, centerY, (int)(radius * 0.33f), colGrid);
    canvas->drawCircle(centerX, centerY, (int)(radius * 0.66f), colGrid);
    canvas->drawCircle(centerX, centerY, radius, colGrid);

    // 十字刻度线
    canvas->drawFastHLine(centerX - radius, centerY, radius * 2, colGrid);
    canvas->drawFastVLine(centerX, centerY - radius, radius * 2, colGrid);

    // 2. 旋转的绿磷雷达扫描扇线 (Phosphor Radar Sweep Line)
    // 周期约 3.6 秒一整圈 (角速度 100 deg/s)
    float sweepAngleRad = (float)((nowMs % 3600) / 3600.0f) * 2.0f * (float)M_PI;
    int sweepEndX = centerX + (int)(cosf(sweepAngleRad) * radius);
    int sweepEndY = centerY + (int)(sinf(sweepAngleRad) * radius);
    canvas->drawLine(centerX, centerY, sweepEndX, sweepEndY, canvas->color565(50, 255, 80));

    // 3. 若雪橇在正面，绘制雷达目标锁定框 (准星精确锁定鲁道夫发光红鼻子)
    if (s_telemetry.isVisible && s_phase == SantaPhase::MISSION_ACTIVE) {
        int tx = (s_rudolphScreenX >= -10 && s_rudolphScreenX < canvas->width() + 10) ? s_rudolphScreenX : s_telemetry.screenX;
        int ty = (s_rudolphScreenY >= -10 && s_rudolphScreenY < canvas->height() + 10) ? s_rudolphScreenY : s_telemetry.screenY;
        if (tx >= 0 && tx < canvas->width() && ty >= 0 && ty < canvas->height()) {
            uint16_t colLock = ((nowMs / 200) % 2) ? canvas->color565(80, 255, 100) : canvas->color565(20, 160, 40);
            canvas->drawRect(tx - 7, ty - 7, 15, 15, colLock);
            canvas->drawFastHLine(tx - 11, ty, 4, colLock);
            canvas->drawFastHLine(tx + 8, ty, 4, colLock);
            canvas->drawFastVLine(tx, ty - 11, 4, colLock);
            canvas->drawFastVLine(tx, ty + 8, 4, colLock);
            canvas->setTextDatum(top_left);
            canvas->setTextColor(colLock);
            canvas->drawString("TRK: RUDOLPH", tx + 9, ty - 10);
        }
    }
}

