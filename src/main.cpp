#include <Arduino.h>
#include <sys/time.h>
#include "core/log_manager.h"
#include <M5Cardputer.h>
#include "core/tle_data.h"
#include "core/sgp4_calc.h"
#include "core/coord_transform.h"
#include "core/earth_renderer.h"
#include "core/observation_predictor.h"
#include "core/tle_updater.h"
#include "core/orbit_data_provider.h"
#include "core/i18n.h"
#include "core/encyclopedia.h"
#include "core/image_utils.h"
#include "core/spring_animator.h"
#include "core/santa_tracker.h"
#include "core/space_weather_manager.h"

// Helper to convert UTC date/time to Unix timestamp
uint32_t convertGNSSDateToUnix(int year, int month, int day, int hour, int min, int sec) {
    int days = 0;
    for (int y = 1970; y < year; ++y) days += (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
    const int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (int m = 1; m < month; ++m) {
        days += days_in_month[m - 1];
        if (m == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) days++;
    }
    days += day - 1;
    return ((days * 24 + hour) * 60 + min) * 60 + sec;
}

#include <memory>
#include "hal/hal_imu.h"
#include "hal/hal_gnss.h"
#include "hal/hal_wifi.h"
#include "core/attitude_estimator.h"
#include "core/position_manager.h"
#include "core/sun_calculator.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "M5Chain.h"
#include <esp_task_wdt.h>

Chain M5Chain;

// MonoState 移至 ChainMonoView

#include "core/mono_animator.h"
#include "core/hardware_config.h"
#include "ui/hardware_wizard_view.h"
#include "core/radio_manager.h"
#include "ui/rf_console_view.h"
#include "ui/dialog_views.h"
#include "ui/startup_view.h"
#include "hardware/chain_mono_view.h"

// 硬件外设由 HardwareConfig 动态管理并根据 NVS 配置定向初始化
bool isMonoInitialized = false;
uint8_t mono_id = 0;
uint8_t operation_status = 0;

HardwareWizardView hardware_wizard;

#include "gimbal/gimbal_controller.h"
GimbalController gimbal;
#include "ui/servo_test_view.h"
ServoTestView servo_test_view(gimbal);
#include "ui/wifi_setup_view.h"
WifiSetupView wifi_setup_view;
#include "ui/sat_select_view.h"
#include "ui/recommendation_view.h"
#include "core/orbit_utils.h"
#include "core/radio_tracking_pipeline.h"
#include "gimbal/gimbal_tracking_pipeline.h"
SatSelectView sat_select_view;
RecommendationView recommendation_view;
#include "ui/sat_focus_drawer.h"
#include "core/text_utils.h"
#include "core/space_audio.h"

#include "core/mono_icons.h"

void drawCortanaCircle(uint8_t* buffer) {
    drawMonoVisualAnimation(buffer);
}



extern HalImu* imu;
extern HalGnss* gnss;

EarthRenderer* earth_renderer = nullptr;

inline void applyNightVisionFilter(LGFX_Sprite* canvas) {
    ImageUtils::applyNightVisionFilter(canvas);
}

#include "ui/screen_off_overlay.h"

enum ScreenPowerState {
    SCREEN_STATE_ON = 0,
    SCREEN_STATE_COUNTDOWN = 1,
    SCREEN_STATE_OFF = 2
};
ScreenPowerState g_screenPowerState = SCREEN_STATE_ON;
bool g_isScreenOff = false;
unsigned long g_screenCountdownStartMs = 0;
const unsigned long SCREEN_COUNTDOWN_DURATION_MS = 3000;

inline void pushCanvasWithFilter() {
    if (g_screenPowerState == SCREEN_STATE_COUNTDOWN && earth_renderer) {
        unsigned long elapsed = millis() - g_screenCountdownStartMs;
        int remainingSec = 3 - (int)(elapsed / 1000);
        if (remainingSec < 1) remainingSec = 1;
        if (remainingSec > 3) remainingSec = 3;
        float prog = (float)elapsed / (float)SCREEN_COUNTDOWN_DURATION_MS;
        if (prog > 1.0f) prog = 1.0f;
        ScreenOffOverlay::draw(earth_renderer->getCanvas(), remainingSec, prog);
    }
    ImageUtils::pushCanvasWithFilter(earth_renderer);
}

enum AppState {
    STATE_MAIN,
    STATE_WIFI_SETUP,
    STATE_SAT_SELECT,
    STATE_LANG_SELECT,
    STATE_SERVO_TEST,
    STATE_HW_WIZARD
};
AppState appState = STATE_MAIN;
int langSelectedIndex = 0;
void saveCustomSatellites();
void saveSelectedSatellites();
void loadSelectedSatellites();



int satSelectedIndex = 0;

AttitudeEstimator* attitude = nullptr;
PositionManager* pos_manager = nullptr;
SunCalculator* sun_calc = nullptr;

#include "core/recent_launch_item.h"
#include "core/orbit_data_provider.h"
#include "core/json_parser.h"



// 全局变量定义
static uint32_t parseTleEpoch(const String& line1) {
    if (line1.length() < 32) return 0;
    int offset = 0;
    if (line1.length() >= 9 && line1[8] == 'U') {
        offset = 1; // 容错非标 6 位目录号导致的 1 列后移
    }
    String yrStr = line1.substring(18 + offset, 20 + offset);
    String dayStr = line1.substring(20 + offset, 32 + offset);
    int yr = yrStr.toInt();
    double days = dayStr.toDouble();
    
    int year = (yr < 57) ? (2000 + yr) : (1900 + yr);
    
    auto isLeap = [](int y) {
        return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    };
    
    uint32_t seconds = 0;
    for (int y = 1970; y < year; ++y) {
        seconds += isLeap(y) ? 366 * 86400 : 365 * 86400;
    }
    seconds += (uint32_t)((days - 1.0) * 86400.0);
    return seconds;
}
extern SatSelectTab currentSatTab;
extern std::vector<RecentLaunchItem> g_recentLaunches;
extern int recentLaunchSelectedIndex;
extern bool g_recentLaunchFocusMode;
extern String recentLaunchActiveBatchId;
extern volatile bool recentLaunchDownloading;
extern volatile bool recentLaunchDownloadSuccess;
extern String recentLaunchErrorMsg;

SatSelectTab currentSatTab = TAB_ENCYCLOPEDIA;
std::vector<RecentLaunchItem> g_recentLaunches;
int recentLaunchSelectedIndex = 0;
bool g_recentLaunchFocusMode = false;
String recentLaunchActiveBatchId = "";
volatile bool recentLaunchDownloading = false;
volatile bool recentLaunchDownloadSuccess = false;
volatile bool g_timeSynced = false;

// 卫星百科分类筛选状态已移至 SatSelectView


bool g_showCategoryFilterDialog = false;
uint16_t g_selectedCategoryMask = 0; // 0 表示全选（无过滤）
uint16_t g_tempCategoryMask = 0;
int g_categoryFocusIndex = 0;
std::vector<int> g_encyclopediaFilteredIndices;

void updateEncyclopediaFilteredList();

// FreeRTOS Mutex to protect g_satellites data structure from concurrent read/write race conditions
SemaphoreHandle_t g_satMutex = NULL;

void lockSatMutex() {
    if (g_satMutex) xSemaphoreTake(g_satMutex, portMAX_DELAY);
}

void unlockSatMutex() {
    if (g_satMutex) xSemaphoreGive(g_satMutex);
}

SemaphoreHandle_t g_passMutex = NULL;

void lockPassMutex() {
    if (g_passMutex) xSemaphoreTake(g_passMutex, portMAX_DELAY);
}

void unlockPassMutex() {
    if (g_passMutex) xSemaphoreGive(g_passMutex);
}

volatile bool g_networkActive = false;
static volatile int s_networkActiveCount = 0;
static volatile uint32_t s_lastNetworkFinishedMs = 0;
struct NetworkActiveGuard {
    NetworkActiveGuard() {
        s_networkActiveCount++;
        g_networkActive = true;
    }
    ~NetworkActiveGuard() {
        if (s_networkActiveCount > 0) s_networkActiveCount--;
        g_networkActive = (s_networkActiveCount > 0);
        if (!g_networkActive) {
            s_lastNetworkFinishedMs = millis();
        }
    }
};

// 内存安全检查阈值：确保有足够内部 RAM 分配网络任务栈 (4-5KB)
// 任务栈需要连续 4-5KB (MaxBlock >= 3.5KB)，总可用堆保持在 9KB 以上即可安全运行
static const size_t MIN_SAFE_HEAP_FOR_NETWORK = 9000;
static const size_t MIN_SAFE_BLOCK_FOR_NETWORK = 3500;

inline bool isSystemMemorySafeForNetwork() {
    size_t freeH = ESP.getFreeHeap();
    size_t maxB = ESP.getMaxAllocHeap();
    if (freeH < MIN_SAFE_HEAP_FOR_NETWORK || maxB < MIN_SAFE_BLOCK_FOR_NETWORK) {
        LOG_W("APP", "Insufficient memory for network ops! Free: %u, MaxBlock: %u", (unsigned int)freeH, (unsigned int)maxB);
        return false;
    }
    return true;
}

extern TaskHandle_t predictorTaskHandle;

struct PredictorTaskSuspendGuard {
    NetworkActiveGuard netActiveGuard;
    PredictorTaskSuspendGuard() {
        LOG_I("APP", "Predictor task cooperative yield for network ops");
        int waitTicks = 0;
        while (g_orbitCalculating && waitTicks < 35) {
            vTaskDelay(pdMS_TO_TICKS(10));
            waitTicks++;
        }
    }
    ~PredictorTaskSuspendGuard() {
        LOG_I("APP", "Predictor task cooperative resume after network ops");
    }
};

std::vector<String> g_savedRecentLaunchSelBatchIds;

std::vector<RecentLaunchItem> g_pendingRecentLaunches;
volatile bool g_recentLaunchesPending = false;
volatile bool g_recentLaunchRefreshPending = false;

// 唯一代表卫星及其缓存（仅用于 Focus 追踪模式）
TLEData g_repSatTLE;
SGP4Calc g_repSatCalc;
RecentLaunchRealtimeCache g_repSatCache;
bool g_repSatInitialized = false;
String g_repSatName = "";
uint32_t recentLaunchDownloadFinishedMs = 0;
uint32_t downloadFinishedMs = 0;
AppState g_wifiSetupReturnState = STATE_SAT_SELECT;

void exitWiFiSetupScreen() {
    if (g_wifiSetupReturnState == STATE_WIFI_SETUP) {
        g_wifiSetupReturnState = STATE_MAIN;
    }
    appState = g_wifiSetupReturnState;
    wifi_setup_view.reset();
    if (!HalWifi::isConnected()) {
        HalWifi::disconnect();
    }
}
bool showListHelp = false;
bool isCameraTransitioning = false;
float targetZoom = 0.95f;

// 百科详情页手动翻页状态
bool g_descManualScrolled = false;
int g_descManualYOffset = 0;
int g_descMaxScroll = 0;
int g_descBounceTrigger = 0;
int g_objPageBounceTrigger = 0;
int g_recBounceTrigger = 0;
int g_satLimitShakeTrigger = 0; // 卫星选择达到上限时的阻尼抖动动效触发器

// Level 3 Objects 分页数据结构与状态
bool recentLaunchInObjectsView = false;
int recentLaunchObjectPage = 0;


Level3ObjectList g_level3Objects;

inline void autoAssignIconAndColor(const String& name, SatIconType& icon, uint16_t& color) {
    OrbitUtils::autoAssignIconAndColor(name, icon, color);
}
inline double getGeoSlotLongitude(uint32_t noradId, const String& slotStr) {
    return OrbitUtils::getGeoSlotLongitude(noradId, slotStr);
}
inline void calculateGeoSatPosition(double satLonDeg, double userLatDeg, double userLonDeg, double userAltMeters, 
                                    GeodeticCoord& outGeo, ECEFCoord& outEcef, TopocentricCoord& outTopo, double& outSkewDeg) {
    OrbitUtils::calculateGeoSatPosition(satLonDeg, userLatDeg, userLonDeg, userAltMeters, outGeo, outEcef, outTopo, outSkewDeg);
}
inline String getShortNameForDisplay(const String& fullName, uint32_t epoch) {
    return OrbitUtils::getShortNameForDisplay(fullName, epoch);
}
inline void assignShortNameAndIcon(RecentLaunchItem& item) {
    OrbitUtils::assignShortNameAndIcon(item);
}
inline void calculateFormationsForItems(std::vector<RecentLaunchItem>& items, const std::vector<std::vector<float>>* providedPhases = nullptr) {
    OrbitUtils::calculateFormationsForItems(items, providedPhases);
}

void initRecentLaunchCalcs(RecentLaunchItem& item) {
    if (!item.selected) {
        item.calc.reset();
        item.cache.lastGeoValid = false;
        item.cache.isVisible = false;
        item.cache.isRadioPassing = false;
        item.cache.prop.reset();
        item.cache.cache.clearAndShrink();
        return;
    }
    
    // 极速内存路径：若已有代表星 TLE，使用 Copy-on-Write 在内存瞬时初始化独立 SGP4 运算器（0 磁盘 I/O，无锁线程安全）
    if (item.repTLE.line1.length() >= 14 && item.repTLE.line2.length() >= 14) {
        if (!item.calc) {
            auto newCalc = std::make_shared<SGP4Calc>();
            newCalc->init(item.repTLE);
            item.calc = newCalc;
        }
        item.cache.lastGeoValid = false;
        item.cache.isVisible = false;
        item.cache.prop.reset();
        if (item.batchId == recentLaunchActiveBatchId) {
            g_repSatTLE = item.repTLE;
            if (item.calc) {
                g_repSatCalc = *(item.calc);
            }
            g_repSatName = item.repSatName.length() > 0 ? item.repSatName : item.displayName;
            g_repSatInitialized = true;
            g_repSatCache = item.cache;
        }
        return;
    }

    // 兜底慢速路径：仅在缺少 TLE 且无后台下载时才读取原始文件，加看门狗重置与让出 CPU
    if (recentLaunchDownloading) return;
    if (!LittleFS.exists("/json_recent_raw.jsonl")) return;

    File f = LittleFS.open("/json_recent_raw.jsonl", "r");
    if (f) {
        JSONParser parser;
        int lineCnt = 0;
        while (f.available()) {
            lineCnt++;
            String singleLine = f.readStringUntil('\n');
            singleLine.trim();
            if (singleLine.length() == 0) continue;
            
            OrbitRecord record;
            if (parser.parse(singleLine, record)) {
                if (record.getBatchId() == item.batchId) {
                    auto newCalc = std::make_shared<SGP4Calc>();
                    newCalc->init(record);
                    item.calc = newCalc;
                    item.cache.lastGeoValid = false;
                    item.cache.isVisible = false;
                    item.cache.prop.reset();
                    item.repTLE.name = record.name;
                    item.repTLE.baseScore = 0;
                    SGP4Calc::buildPseudoTle(record, item.repTLE.line1, item.repTLE.line2);
                    
                    if (item.batchId == recentLaunchActiveBatchId) {
                        g_repSatTLE = item.repTLE;
                        g_repSatCalc = *(item.calc);
                        g_repSatName = record.name;
                        g_repSatInitialized = true;
                        g_repSatCache = item.cache;
                    }
                    break;
                }
            }
            if (lineCnt % 50 == 0) {
                esp_task_wdt_reset();
                taskYIELD();
            }
        }
        f.close();
    }
}

void loadLevel3ObjectsPage(const RecentLaunchItem& item, int page) {
    OrbitDataProvider::loadLevel3ObjectsPage(item, page);
}

void getRepresentativeOrbitParams(const String& line2, float& inclination, float& avgAlt) {
    if (line2.length() < 63) {
        inclination = 0;
        avgAlt = 0;
        return;
    }
    // Inclination: characters 9-16 (0-indexed, 8 to 16)
    inclination = line2.substring(8, 16).toFloat();
    // Eccentricity: characters 27-33 (0-indexed, 26 to 33)
    float ecc = ("0." + line2.substring(26, 33)).toFloat();
    // Mean Motion: characters 53-63 (0-indexed, 52 to 63)
    float meanMotion = line2.substring(52, 63).toFloat();
    if (meanMotion > 0) {
        double n = meanMotion * 2.0 * 3.141592653589793 / 86400.0;
        double mu = 3.986004418e14;
        double a = pow(mu / (n * n), 1.0 / 3.0) / 1000.0;
        avgAlt = a - 6378.137;
    } else {
        avgAlt = 0;
    }
}
String recentLaunchErrorMsg = "";
bool recentLaunchBypassed = false;
// Set to 80 (63 curated builtin + 17 custom) to ensure all entries fit while keeping ample internal RAM
const int MAX_SATELLITES = 80;
SatRealtimeCache g_satCaches[MAX_SATELLITES];
int NUM_BUILTIN_SATELLITES = 0;
int NUM_SATELLITES = 0;

SatProfile g_satellites[MAX_SATELLITES];

// 按需同步指定百科/自定义卫星的 SGP4 运算器与轨迹缓存生命周期（调用前须持有 lockSatMutex）
void syncSatCalcAndCacheLocked(int idx) {
    if (idx < 0 || idx >= NUM_SATELLITES) return;
    SatProfile& sat = g_satellites[idx];
    if (!sat.selected || sat.type == SAT_TYPE_GEO_TV) {
        sat.calc.reset();
        g_satCaches[idx].lastGeoValid = false;
        g_satCaches[idx].isVisible = false;
        g_satCaches[idx].isRadioPassing = false;
        g_satCaches[idx].prop.reset();
        g_satCaches[idx].cache.clearAndShrink();
        return;
    }
    if (sat.tle.line1.length() >= 68 && sat.tle.line2.length() >= 68) {
        // Copy-on-Write: 构建全新的 SGP4Calc 实例完成后再替换共享指针，使 Core 1 渲染线程可无锁独占调用 getTEMEFast
        auto newCalc = std::make_shared<SGP4Calc>();
        newCalc->init(sat.tle);
        sat.calc = newCalc;
        g_satCaches[idx].prop.reset();
        g_satCaches[idx].cache.clearAndShrink();
    }
}

void syncAllSatCalcs() {
    lockSatMutex();
    for (int i = 0; i < NUM_SATELLITES; i++) {
        syncSatCalcAndCacheLocked(i);
    }
    unlockSatMutex();
}

// We use a simulated time starting near the TLE epoch for Phase 3 offline testing
volatile uint32_t current_unix = 0; // Will be set in setup()
int32_t timeMachineOffset = 0;
// 弹簧平滑时间机器: 采用临界阻尼 (damping=1.0) 消除时间超调回弹与抽动
SpringValue g_smoothTimeMachineOffset(0.0f, SpringConfig(0.18f, 1.0f, false));
unsigned long last_update = 0;
unsigned long gnssStartTime = 0;
bool gnssManualMode = false;
bool gnssTimedOut = false;
bool gnssLocationFixed = false; // True once GNSS provides a real position fix
bool isSatViewMode = false;
bool g_santaFocusMode = false;
int focusSatIndex = -1;
float currentZoom = 0.95f;
uint8_t currentBrightness = 128;

// 校验并自动修复 Sat View 模式下的焦点卫星与最近发射选中状态
inline void validateSatViewFocusState() {
    OrbitUtils::validateSatViewFocusState();
}

// double baseUserLat = 22.85; // Nanning (test location)
// double baseUserLon = 108.33;
double baseUserLat = 39.90; // Beijing
double baseUserLon = 116.40;
double baseUserAlt = 0.0; // Altitude in meters

inline void doScreenshot() {
    ImageUtils::captureScreenshot(earth_renderer);
}
// Helper to pre-calculate orbits with caching
inline void calculateOrbit(SGP4Calc& calc, uint32_t baseTime, OrbitCache& cache, int& calcCount, bool isTimeScrolling, bool forceUpdate = false) {
    OrbitUtils::calculateOrbit(calc, baseTime, cache, calcCount, isTimeScrolling, forceUpdate);
}

#include "core/observation_predictor.h"

TaskHandle_t predictorTaskHandle = NULL;
TaskHandle_t imuTaskHandle = NULL; // IMU task handle, used to pause IMU during Grove bus probing
SemaphoreHandle_t g_i2cBusMutex = NULL; // 全局 I2C 总线互斥锁，防止 Cap HY2.0 (8/9) 与 IMU 冲突
std::vector<PassEvent> recommendedPasses;
bool showRecommendations = false;
int passScrollIndex = 0;

bool catExpanded[4] = {false, false, false, false};
std::vector<TreeItem> displayTree;
int selectedPassIndex = -1; // For detail view
volatile uint32_t g_passTreeVersion = 1;

void rebuildTree(uint32_t current_unix) {
    lockPassMutex();
    rebuildTreeLocal(displayTree, recommendedPasses, current_unix);
    g_passTreeVersion++;
    unlockPassMutex();
}

void updateChainMonoDisplay() {
    ChainMonoView::update();
}

// IMU Lock State
bool isImuLocked = false;
float lockedPitch = 0;
float lockedRoll = 0;
float lockedYaw = 0;

unsigned long bootTime = 0;
bool showHelp = false;
bool showHud = true;
bool isManualLocationMode = false;
// removed duplicate isSatViewMode
float basePitch = 0.0f; // Stores initial pitch for relative view
float baseRoll = 0.0f;  // Stores initial roll for relative view
bool predictionsReady = false;
int predictionProgress = 0;
volatile bool cancelPrediction = false;
uint32_t lastPredictionBaseTime = 0;
bool manualWifiToggle = false;
std::vector<int> entrySelectedSatellites;
bool entryRecentLaunchFocusMode = false;
String entryRecentLaunchActiveBatchId = "";

// Custom Satellite Input State
String noradInput = "";
String downloadErrorMsg = "";
int deleteConfirmIndex = -1;
bool isDownloadingCustom = false;


volatile bool triggerPrediction = true;
uint32_t lastTimeAdjustMillis = 0;
volatile uint32_t g_currentPredictingBaseTime = 0;

int getTotalSelectedSatelliteCount() {
    int count = 0;
    lockSatMutex();
    for (int i = 0; i < NUM_SATELLITES; i++) {
        if (g_satellites[i].selected) {
            count++;
        }
    }
    for (const auto& item : g_recentLaunches) {
        if (item.selected) {
            count++;
        }
    }
    unlockSatMutex();
    return count;
}

bool isCandidateForPassPrediction(int satIndex) {
    if (satIndex < 0 || satIndex >= NUM_SATELLITES) return false;
    
    bool isSel = false;
    SatelliteType type = SAT_TYPE_VISUAL;
    TLEData tle;
    float stdMag = 3.0f;
    uint32_t noradId = 0;
    
    lockSatMutex();
    isSel = g_satellites[satIndex].selected;
    if (isSel) {
        type = g_satellites[satIndex].type;
        tle = g_satellites[satIndex].tle;
        stdMag = g_satellites[satIndex].stdMag;
        noradId = g_satellites[satIndex].noradId;
    }
    unlockSatMutex();
    
    if (!isSel) return false;
    
    // 1. 严格排除非近地/无过境预测意义的目标：静止电视星、深空探测器、历史无轨道目标
    if (type == SAT_TYPE_GEO_TV || type == SAT_TYPE_DEEP_SPACE || type == SAT_TYPE_HISTORICAL) {
        return false;
    }
    
    // 2. TLE 完整性检查
    if (tle.line1.length() < 14 || tle.line2.length() < 63) return false;
    
    // 3. 轨道高度纳秒级快检：必须是近地轨道（LEO），每日运行圈数 mm >= 11.5（对应高度 < 1500km）
    // 瞬间排除中高轨（MEO 如 GPS/北斗、GEO/HEO 如静止卫星），避免无意义的 SGP4 积分运算开销
    double meanMotion = tle.line2.substring(52, 63).toDouble();
    if (meanMotion < 11.5) {
        return false;
    }
    
    // 4. 百科收录卫星检查：如果是业余无线电卫星，直接放行（支持全天候无线电通联）；若是纯目视卫星，则要求目视可见标签与高亮度
    bool isRadioSat = (type == SAT_TYPE_HAM);
    if (satIndex < NUM_BUILTIN_SATELLITES) {
        const EncyclopediaEntry* entry = Encyclopedia::getEntryByNorad(noradId);
        if (entry) {
            if ((entry->flags & FLAG_RADIO) != 0) {
                isRadioSat = true;
            }
            if (!isRadioSat) {
                bool isVisualVisible = (entry->flags & FLAG_VISIBLE) != 0;
                bool isHighBrightness = (entry->stdMag <= 4.2f);
                if (!isVisualVisible || !isHighBrightness) {
                    return false; // 排除暗弱且非无线电的目标
                }
            }
        }
    } else {
        // 自定义添加卫星：非无线电卫星若标准星等暗于 4.2 则排除
        if (!isRadioSat && stdMag > 4.2f) return false;
    }
    
    return true;
}

void predictorTask(void* parameter) {
    while (true) {
        static unsigned long lastLoopPrintMs = 0;
        // Heartbeat print disabled to prevent Serial multi-core deadlocks
        if (!triggerPrediction || g_networkActive || !g_timeSynced || lastTimeAdjustMillis != 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        
        // 智能动态等待：仅在刚刚结束网络操作时等待 1.5s 供系统回收堆内存；纯离线交互仅等待 150ms 防抖，立省近 2 秒！
        predictionProgress = 0;
        uint32_t msSinceNet = millis() - s_lastNetworkFinishedMs;
        if (s_lastNetworkFinishedMs != 0 && msSinceNet < 1500) {
            vTaskDelay(pdMS_TO_TICKS(1500 - msSinceNet));
        } else {
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        
        if (g_networkActive) {
            continue;
        }
        
        // Heap Protection: 检查剩余总内存和最大连续内存块（单星受限计算峰值开销仅需约 500B，4500/1200 阈值拥有近 9 倍安全裕度）
        if (ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
            LOG_I("APP", "Predictor task deferred: low heap safety guard triggered (free: %u, maxBlock: %u)", 
                  (unsigned int)ESP.getFreeHeap(), (unsigned int)ESP.getMaxAllocHeap());
            vTaskDelay(pdMS_TO_TICKS(1000));
            triggerPrediction = true; // 保持触发状态，等内存恢复后重试
            continue;
        }
        
        triggerPrediction = false;
        cancelPrediction = false; // 重置取消状态
        g_orbitCalculating = true;
        
        try {
            ObservationPredictor predictor(baseUserLat, baseUserLon, baseUserAlt / 1000.0, pos_manager);
            
            // Use simulated time for predictions
            uint32_t startTime = current_unix + timeMachineOffset;
            g_currentPredictingBaseTime = startTime;
            
            // 1. 收集满足预测条件的候选卫星与近期发射项
            std::vector<int> candidateSatIndices;
            for (int i = 0; i < NUM_SATELLITES; i++) {
                if (isCandidateForPassPrediction(i)) {
                    candidateSatIndices.push_back(i);
                }
            }
            
            std::vector<int> candidateRLIndices;
            lockSatMutex();
            for (int r = 0; r < (int)g_recentLaunches.size(); r++) {
                if (g_recentLaunches[r].selected) {
                    candidateRLIndices.push_back(r);
                }
            }
            unlockSatMutex();
            
            int totalCandidates = candidateSatIndices.size() + candidateRLIndices.size();
            
            if (totalCandidates == 0) {
                std::vector<PassEvent> emptyPasses;
                std::vector<TreeItem> emptyTree;
                rebuildTreeLocal(emptyTree, emptyPasses, current_unix + timeMachineOffset);
                
                lockPassMutex();
                recommendedPasses.swap(emptyPasses);
                displayTree.swap(emptyTree);
                predictionsReady = true;
                lastPredictionBaseTime = startTime;
                g_currentPredictingBaseTime = 0;
                g_passTreeVersion++;
                unlockPassMutex();
                
                g_orbitCalculating = false;
                triggerPrediction = false;
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            
            UBaseType_t stackHighWater = uxTaskGetStackHighWaterMark(NULL);
            LOG_I("APP", "[PREDICTOR] Starting calculation: %d candidates (Stack min free: %u words, Free Heap: %u)", 
                  totalCandidates, (unsigned int)stackHighWater, (unsigned int)ESP.getFreeHeap());

            predictionProgress = 0;
            int completedCount = 0;
            
            // === PHASE 1: Fast 24-Hour (Tonight) Pass Calculation (< 300ms) ===
            std::vector<PassEvent> phase1Passes;
            phase1Passes.reserve(8); // 优化：从 24 缩减至 8，立省近 2KB 宝贵堆内存
            bool phase1AbortedByHeap = false;
            
            // 动态配额算法（Phase 1 今晚事件）：单星候选少时配额放大，多星时紧缩，同时受总数 24 限制
            int p1PerSatQuota = (totalCandidates <= 1) ? 6 : ((totalCandidates <= 2) ? 4 : 2);
            
            // Phase 1 - 候选高亮度目视与业余无线电卫星
            for (int satIdx : candidateSatIndices) {
                while (lastTimeAdjustMillis != 0 && !triggerPrediction && !cancelPrediction && !g_networkActive) {
                    esp_task_wdt_reset();
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                vTaskDelay(1);
                esp_task_wdt_reset();
                if (triggerPrediction || cancelPrediction || g_networkActive) break;
                
                if (ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
                    LOG_I("APP", "Predictor task Phase 1 safely limited: heap protection (free: %u, passes: %d)", 
                          (unsigned int)ESP.getFreeHeap(), (int)phase1Passes.size());
                    phase1AbortedByHeap = true;
                    break;
                }
                int p1Remaining = 12 - (int)phase1Passes.size();
                if (p1Remaining <= 0) break;
                
                TLEData tle;
                float stdMag = 3.0f;
                bool isRadioTarget = false;
                uint32_t noradId = 0;
                lockSatMutex();
                tle = g_satellites[satIdx].tle;
                if (g_satellites[satIdx].name.length() > 0) {
                    tle.name = g_satellites[satIdx].name;
                }
                stdMag = g_satellites[satIdx].stdMag;
                if (g_satellites[satIdx].type == SAT_TYPE_HAM) {
                    isRadioTarget = true;
                }
                noradId = g_satellites[satIdx].noradId;
                unlockSatMutex();
                
                if (satIdx < NUM_BUILTIN_SATELLITES) {
                    const EncyclopediaEntry* entry = Encyclopedia::getEntryByNorad(noradId);
                    if (entry && (entry->flags & FLAG_RADIO)) {
                        isRadioTarget = true;
                    }
                }
                
                int p1Target = std::min(p1PerSatQuota, p1Remaining);
                auto passes1 = predictor.predictPasses(tle, stdMag, startTime, 1, isRadioTarget, p1Target);
                for (auto& p : passes1) {
                    p.satSelected = true;
                    p.satIndex = satIdx;
                }
                phase1Passes.insert(phase1Passes.end(), passes1.begin(), passes1.end());
                completedCount++;
                predictionProgress = (completedCount * 50) / (totalCandidates > 0 ? totalCandidates : 1);
            }
            
            // Phase 1 - 近期发射已勾选项（只要勾选就参与计算）
            for (int rlIdx : candidateRLIndices) {
                vTaskDelay(1);
                esp_task_wdt_reset();
                if (triggerPrediction || cancelPrediction || g_networkActive) break;
                
                int p1Remaining = 12 - (int)phase1Passes.size();
                if (p1Remaining <= 0 || ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
                    break;
                }
                
                TLEData rlTle;
                lockSatMutex();
                if (rlIdx >= 0 && rlIdx < (int)g_recentLaunches.size()) {
                    rlTle = g_recentLaunches[rlIdx].repTLE;
                }
                unlockSatMutex();
                
                if (rlTle.line1.length() >= 14 && rlTle.line2.length() >= 14) {
                    int p1Target = std::min(p1PerSatQuota, p1Remaining);
                    auto passes1 = predictor.predictPasses(rlTle, 3.0, startTime, 1, false, p1Target);
                    for (auto& p : passes1) {
                        p.satSelected = true;
                        p.satIndex = -100;
                    }
                    phase1Passes.insert(phase1Passes.end(), passes1.begin(), passes1.end());
                }
                completedCount++;
                predictionProgress = (completedCount * 50) / (totalCandidates > 0 ? totalCandidates : 1);
            }
            
            if (triggerPrediction || cancelPrediction || g_networkActive) {
                if (g_networkActive) triggerPrediction = true;
                cancelPrediction = false;
                g_orbitCalculating = false;
                g_currentPredictingBaseTime = 0;
                continue;
            }
            
            // 若因低内存中断且未算到有效事件，尝试重试最多 2 次，超出后直接放行降级处理，杜绝死锁循环
            if (phase1AbortedByHeap && phase1Passes.empty() && totalCandidates > 0) {
                static int s_lowHeapRetryCount = 0;
                if (++s_lowHeapRetryCount <= 2) {
                    LOG_W("APP", "Predictor task Phase 1 incomplete due to low heap. Retrying in 1.5s (%d/2)...", s_lowHeapRetryCount);
                    g_orbitCalculating = false;
                    triggerPrediction = true;
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    continue;
                } else {
                    LOG_W("APP", "Predictor task low heap retries exhausted. Proceeding with available memory.");
                    s_lowHeapRetryCount = 0;
                }
            }
            
            // === 零内存分配就地整理 Phase 1 今夜过境 ===
            uint32_t nowTs1 = current_unix + timeMachineOffset;
            phase1Passes.erase(std::remove_if(phase1Passes.begin(), phase1Passes.end(), [nowTs1](const PassEvent& p) {
                return p.losTime < nowTs1;
            }), phase1Passes.end());

            // 排序规则：首先类型优先（肉眼可见在先，无线电在后），同类型按星级降序，同星级再按时间先后
            std::sort(phase1Passes.begin(), phase1Passes.end(), [](const PassEvent& a, const PassEvent& b) {
                int typeA = (a.isRadioPass || a.eventType == 8) ? 1 : 0;
                int typeB = (b.isRadioPass || b.eventType == 8) ? 1 : 0;
                if (typeA != typeB) return typeA < typeB;
                if (a.score != b.score) return a.score > b.score;
                return a.aosTime < b.aosTime;
            });
            if (phase1Passes.size() > 12) {
                phase1Passes.resize(12);
            }
            
            std::vector<TreeItem> tempDisplayTree1;
            tempDisplayTree1.reserve(phase1Passes.size() + 4);
            rebuildTreeLocal(tempDisplayTree1, phase1Passes, nowTs1);
            
            lockPassMutex();
            recommendedPasses = phase1Passes; // 快速快照发布至 UI（此时受限至多 24 项，开销极低）
            displayTree.swap(tempDisplayTree1);
            if (passScrollIndex >= (int)displayTree.size()) {
                passScrollIndex = displayTree.empty() ? 0 : (int)displayTree.size() - 1;
            }
            predictionsReady = true;
            lastPredictionBaseTime = startTime;
            g_passTreeVersion++;
            unlockPassMutex();
            
            tempDisplayTree1.clear();
            tempDisplayTree1.shrink_to_fit();
            
            // === PHASE 2: Background 7-Day Full Pass Calculation ===
            completedCount = 0;
            std::vector<PassEvent> allPasses = std::move(phase1Passes); // 0 拷贝所有权移交，杜绝多 vector 并存内存膨胀！
            
            auto isAlreadyInAllPasses = [&](const PassEvent& p) -> bool {
                for (const auto& exist : allPasses) {
                    if (exist.satName == p.satName && abs((long)(exist.aosTime - p.aosTime)) < 120) {
                        return true;
                    }
                }
                return false;
            };

            // 动态配额算法（Phase 2 全周事件）：
            // 候选只有 1 颗星时单星配额放大至 16 次，预测满 7 天，让单星爱好者看满整周通联/目视窗口；
            // 候选增多时单星配额逐步紧缩，同时受全局总容量 32 条硬性限制，彻底杜绝内存溢出
            int perSatQuota = 4;
            if (totalCandidates <= 1) {
                perSatQuota = 16;
            } else if (totalCandidates == 2) {
                perSatQuota = 10;
            } else if (totalCandidates <= 4) {
                perSatQuota = 6;
            } else {
                perSatQuota = 4;
            }

            // Phase 2 - 候选高亮度目视收录卫星
            for (int satIdx : candidateSatIndices) {
                while (lastTimeAdjustMillis != 0 && !triggerPrediction && !cancelPrediction && !g_networkActive) {
                    esp_task_wdt_reset();
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                vTaskDelay(1);
                esp_task_wdt_reset();
                if (triggerPrediction || cancelPrediction || g_networkActive) break;
                
                if (ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
                    LOG_I("APP", "Predictor task Phase 2 safely limited: heap protection (%u bytes free, %d passes)", 
                          ESP.getFreeHeap(), (int)allPasses.size());
                    break;
                }
                
                TLEData tle;
                float stdMag = 3.0f;
                bool isRadioTarget = false;
                uint32_t noradId = 0;
                lockSatMutex();
                tle = g_satellites[satIdx].tle;
                if (g_satellites[satIdx].name.length() > 0) {
                    tle.name = g_satellites[satIdx].name;
                }
                stdMag = g_satellites[satIdx].stdMag;
                if (g_satellites[satIdx].type == SAT_TYPE_HAM) {
                    isRadioTarget = true;
                }
                noradId = g_satellites[satIdx].noradId;
                unlockSatMutex();
                
                if (satIdx < NUM_BUILTIN_SATELLITES) {
                    const EncyclopediaEntry* entry = Encyclopedia::getEntryByNorad(noradId);
                    if (entry && (entry->flags & FLAG_RADIO)) {
                        isRadioTarget = true;
                    }
                }
                
                int currentSatTarget = perSatQuota;
                // 仅 1~2 颗星时算力内存极充沛，预测满 7 天；卫星多于 6 颗时为保障流畅度预测 3 天
                int daysToPredict = (totalCandidates <= 2) ? 7 : (isRadioTarget ? 3 : ((candidateSatIndices.size() > 6) ? 3 : 7));
                // 消除首日重复推算：首日已在 Phase 1 完整精算过，Phase 2 从 Day 2 起算（前留 15 分钟缓冲防截断）
                uint32_t p2StartTime = (daysToPredict > 1) ? (startTime + 86400 - 900) : startTime;
                int p2Days = (daysToPredict > 1) ? (daysToPredict - 1) : 1;
                auto passes = predictor.predictPasses(tle, stdMag, p2StartTime, p2Days, isRadioTarget, currentSatTarget);
                // 质量优先排序
                std::sort(passes.begin(), passes.end(), [](const PassEvent& a, const PassEvent& b) {
                    if (a.score != b.score) return a.score > b.score;
                    return a.aosTime < b.aosTime;
                });
                int added = 0;
                for (auto& p : passes) {
                    if (added >= currentSatTarget) break;
                    if (!isAlreadyInAllPasses(p)) {
                        p.satSelected = true;
                        p.satIndex = satIdx;
                        if (allPasses.size() < 16) {
                            allPasses.push_back(p);
                            added++;
                        } else {
                            // 槽位已满时对低分项进行优质置换，确保 20 颗星公平竞争，不因槽位满而漏算后排卫星
                            size_t minIdx = 0;
                            for (size_t k = 1; k < allPasses.size(); ++k) {
                                if (allPasses[k].score < allPasses[minIdx].score || 
                                   (allPasses[k].score == allPasses[minIdx].score && allPasses[k].maxElevation < allPasses[minIdx].maxElevation)) {
                                    minIdx = k;
                                }
                            }
                            if (p.score > allPasses[minIdx].score || 
                               (p.score == allPasses[minIdx].score && p.maxElevation > allPasses[minIdx].maxElevation)) {
                                allPasses[minIdx] = p;
                                added++;
                            }
                        }
                    }
                }
                completedCount++;
                predictionProgress = 50 + (completedCount * 50) / (totalCandidates > 0 ? totalCandidates : 1);
            }
            
            // Phase 2 - 近期发射已勾选项
            for (int rlIdx : candidateRLIndices) {
                vTaskDelay(1);
                esp_task_wdt_reset();
                if (triggerPrediction || cancelPrediction || g_networkActive) break;
                
                if (ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
                    LOG_I("APP", "Predictor task Phase 2 safely limited: heap protection (%u bytes free, %d passes)", 
                          ESP.getFreeHeap(), (int)allPasses.size());
                    break;
                }
                
                TLEData rlTle;
                lockSatMutex();
                if (rlIdx >= 0 && rlIdx < (int)g_recentLaunches.size()) {
                    rlTle = g_recentLaunches[rlIdx].repTLE;
                }
                unlockSatMutex();
                
                if (rlTle.line1.length() >= 14 && rlTle.line2.length() >= 14) {
                    int currentRLTarget = perSatQuota;
                    int rlDaysToPredict = (totalCandidates <= 2) ? 7 : ((candidateRLIndices.size() > 6) ? 3 : 7);
                    uint32_t p2RLStartTime = (rlDaysToPredict > 1) ? (startTime + 86400 - 900) : startTime;
                    int p2RLDays = (rlDaysToPredict > 1) ? (rlDaysToPredict - 1) : 1;
                    auto passes = predictor.predictPasses(rlTle, 3.0, p2RLStartTime, p2RLDays, false, currentRLTarget);
                    std::sort(passes.begin(), passes.end(), [](const PassEvent& a, const PassEvent& b) {
                        if (a.score != b.score) return a.score > b.score;
                        return a.aosTime < b.aosTime;
                    });
                    int added = 0;
                    for (auto& p : passes) {
                        if (added >= currentRLTarget) break;
                        if (!isAlreadyInAllPasses(p)) {
                            p.satSelected = true;
                            p.satIndex = -100;
                            if (allPasses.size() < 16) {
                                allPasses.push_back(p);
                                added++;
                            } else {
                                size_t minIdx = 0;
                                for (size_t k = 1; k < allPasses.size(); ++k) {
                                    if (allPasses[k].score < allPasses[minIdx].score || 
                                       (allPasses[k].score == allPasses[minIdx].score && allPasses[k].maxElevation < allPasses[minIdx].maxElevation)) {
                                        minIdx = k;
                                    }
                                }
                                if (p.score > allPasses[minIdx].score || 
                                   (p.score == allPasses[minIdx].score && p.maxElevation > allPasses[minIdx].maxElevation)) {
                                    allPasses[minIdx] = p;
                                    added++;
                                }
                            }
                        }
                    }
                }
                completedCount++;
                predictionProgress = 50 + (completedCount * 50) / (totalCandidates > 0 ? totalCandidates : 1);
            }
            
            predictionProgress = 100;

        
        if (triggerPrediction || cancelPrediction || g_networkActive) {
            if (g_networkActive) triggerPrediction = true;
            cancelPrediction = false;
            g_orbitCalculating = false; // 强行熄灭 Chain Mono 的计算动画
            g_currentPredictingBaseTime = 0;
            continue;
        }
        
        // === 零内存分配的就地整理与容量裁剪，根除多 vector 复制导致的 OOM 崩溃 ===
        uint32_t nowTs = current_unix + timeMachineOffset;
        
        // 1. 就地移除已落山/已结束的事件 (0 字节内存分配)
        allPasses.erase(std::remove_if(allPasses.begin(), allPasses.end(), [nowTs](const PassEvent& p) {
            return p.losTime < nowTs;
        }), allPasses.end());

        // 2. 就地二分分区：今晚（24小时内）事件在前，未来事件在后 (0 字节内存分配)
        uint32_t tonightLimit = getTonightEndUnix(nowTs);
        auto futureBegin = std::partition(allPasses.begin(), allPasses.end(), [tonightLimit](const PassEvent& p) {
            return p.aosTime < tonightLimit;
        });

        // 3. 对未来事件就地按质量评分降序、时间先后升序排序 (0 字节内存分配)
        std::sort(futureBegin, allPasses.end(), [](const PassEvent& a, const PassEvent& b) {
            if (a.score != b.score) return a.score > b.score;
            return a.aosTime < b.aosTime;
        });

        // 4. 就地截断未来事件，总常驻容量控制在 16 个以内 (释放尾部内存，0 字节分配)
        size_t tonightCount = std::distance(allPasses.begin(), futureBegin);
        const size_t TOTAL_MAX_PASSES = 16;
        size_t allowedFuture = (TOTAL_MAX_PASSES > tonightCount) ? (TOTAL_MAX_PASSES - tonightCount) : 0;
        size_t actualFuture = std::distance(futureBegin, allPasses.end());
        if (actualFuture > allowedFuture) {
            allPasses.erase(futureBegin + allowedFuture, allPasses.end());
        }

        // 5. 最终列表整体排序：首先类型优先（肉眼可见在先，无线电在后），同类型按星级降序，同星级再按时间先后
        std::sort(allPasses.begin(), allPasses.end(), [](const PassEvent& a, const PassEvent& b) {
            int typeA = (a.isRadioPass || a.eventType == 8) ? 1 : 0;
            int typeB = (b.isRadioPass || b.eventType == 8) ? 1 : 0;
            if (typeA != typeB) return typeA < typeB;
            if (a.score != b.score) return a.score > b.score;
            return a.aosTime < b.aosTime;
        });

        // 6. 重建显示树并以 swap 零拷贝原子置换至 UI
        std::vector<TreeItem> tempDisplayTree;
        tempDisplayTree.reserve(allPasses.size() + 4);
        rebuildTreeLocal(tempDisplayTree, allPasses, nowTs);
        
        lockPassMutex();
        recommendedPasses.swap(allPasses);
        displayTree.swap(tempDisplayTree);
        if (passScrollIndex >= (int)displayTree.size()) {
            passScrollIndex = displayTree.empty() ? 0 : (int)displayTree.size() - 1;
        }
        predictionsReady = true;
        lastPredictionBaseTime = startTime; // 写入本次成功的基准时间缓存
        g_currentPredictingBaseTime = 0;
        g_passTreeVersion++;
        unlockPassMutex();
        
        allPasses.clear();
        allPasses.shrink_to_fit();
        tempDisplayTree.clear();
        tempDisplayTree.shrink_to_fit();
        
        if (g_orbitCalculating) {
            g_orbitCalculating = false;
            g_readyStartTime = millis(); // Trigger 2-second READY effect
        }
        } catch (const std::bad_alloc& e) {
            LOG_W("APP", "Predictor task caught std::bad_alloc (OOM prevented). Deferring calculation.");
            g_orbitCalculating = false;
            g_currentPredictingBaseTime = 0;
            vTaskDelay(pdMS_TO_TICKS(2000));
        } catch (...) {
            LOG_W("APP", "Predictor task caught unknown exception. Safely recovering.");
            g_orbitCalculating = false;
            g_currentPredictingBaseTime = 0;
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

struct NetworkParams {
    String ssid;
    String pass;
    int32_t channel = 0;
    uint8_t bssid[6] = {0};
    bool hasBssid = false;
    bool shouldSave = false;
};

// 自动向 SatNOGS 开放数据库 (db.satnogs.org API) 联机查询任意 NORAD ID 的下行/上行无线电频率与调制模式
bool fetchSatNogsFrequency(int noradId, String& outDl, String& outUl, String& outMode) {
    PredictorTaskSuspendGuard predGuard;
    delay(50);
    WiFiClient client;
    client.setTimeout(3);
    
    HTTPClient http;
    http.setTimeout(3500);
    http.setConnectTimeout(3500);
    
    String url = "http://db.satnogs.org/api/transmitters/?format=json&norad_cat_id=" + String(noradId);
    http.begin(client, url);
    int httpCode = http.GET();
    bool success = false;
    
    if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        payload.trim();
        if (payload.length() > 0 && payload.startsWith("[")) {
            JsonDocument doc;
            DeserializationError error = deserializeJson(doc, payload);
            if (!error && doc.is<JsonArray>()) {
                JsonArray arr = doc.as<JsonArray>();
                for (JsonObject item : arr) {
                    const char* status = item["status"];
                    if (status && (strcmp(status, "active") == 0 || strcmp(status, "alive") == 0)) {
                        double dlHz = item["down_low"].as<double>();
                        double ulHz = item["up_low"].as<double>();
                        const char* modeStr = item["mode"];
                        
                        if (dlHz > 1e6) {
                            char buf[16];
                            snprintf(buf, sizeof(buf), "%.3f", dlHz / 1e6);
                            outDl = String(buf);
                        }
                        if (ulHz > 1e6) {
                            char buf[16];
                            snprintf(buf, sizeof(buf), "%.3f", ulHz / 1e6);
                            outUl = String(buf);
                        }
                        if (modeStr && strlen(modeStr) > 0) {
                            outMode = modeStr;
                        }
                        if (outDl.length() > 0) {
                            success = true;
                            break;
                        }
                    }
                }
            }
        }
    }
    
    http.end();
    return success;
}

void fetchFrequencies() {
    PredictorTaskSuspendGuard predGuard;
    delay(50);
    std::unique_ptr<WiFiClient> client(new WiFiClient());
    if (!client) return;
    client->setTimeout(2);
    
    std::unique_ptr<HTTPClient> http(new HTTPClient());
    if (!http) return;
    
    http->setTimeout(2000);
    http->setConnectTimeout(2000);
    http->begin(*client, "http://raw.staticdn.net/nongxl/SkyCompass_Satellite/main/data/frequencies.json");
    int httpCode = http->GET();
    if (httpCode != HTTP_CODE_OK) {
        http->end();
        http->begin(*client, "http://raw.githubusercontent.com/nongxl/SkyCompass_Satellite/main/data/frequencies.json");
        httpCode = http->GET();
    }
    if (httpCode == HTTP_CODE_OK) {
        String payload = http->getString();
        http->end();
        client->stop();
        
        payload.trim();
        if (payload.length() > 0 && payload.length() < 10240 && payload.startsWith("{")) {
            JsonDocument doc;
            DeserializationError error = deserializeJson(doc, payload);
            if (!error) {
                for (int i = 0; i < NUM_SATELLITES; i++) {
                    String idStr = String(g_satellites[i].noradId);
                    if (doc.containsKey(idStr)) {
                        String dl = doc[idStr]["freq"].as<String>();
                        String rm = doc[idStr]["mode"].as<String>();
                        String ul = "";
                        String tn = "";
                        if (doc[idStr].containsKey("uplink")) {
                            ul = doc[idStr]["uplink"].as<String>();
                        }
                        if (doc[idStr].containsKey("tone")) {
                            tn = doc[idStr]["tone"].as<String>();
                        }
                        
                        lockSatMutex();
                        g_satellites[i].downlinkFreq = dl;
                        g_satellites[i].radioMode = rm;
                        g_satellites[i].uplinkFreq = ul;
                        g_satellites[i].tone = tn;
                        if (g_satellites[i].type == SAT_TYPE_VISUAL) {
                            g_satellites[i].type = SAT_TYPE_HAM;
                        }
                        unlockSatMutex();
                    }
                }
            }
        } else {
            LOG_I("APP", "Frequencies payload skipped (size: %d)", payload.length());
        }
    } else {
        http->end();
        client->stop();
    }
}

String extractPrefix(String name) {
    name.trim();
    // 1. 如果最后一个字符是字母 (如 'A', 'B' 等)，且倒数第二个是空格或减号，先去掉
    int len = name.length();
    if (len > 2) {
        char last = name.charAt(len - 1);
        char prev = name.charAt(len - 2);
        if (((last >= 'A' && last <= 'Z') || (last >= 'a' && last <= 'z')) && (prev == ' ' || prev == '-')) {
            name = name.substring(0, len - 2);
            name.trim();
            len = name.length();
        }
    }
    // 2. 如果末尾是连续的数字，我们数一下它的长度
    int i = len - 1;
    int digitCount = 0;
    while (i >= 0 && (name.charAt(i) >= '0' && name.charAt(i) <= '9')) {
        digitCount++;
        i--;
    }
    // 如果数字长度 >= 3，且前面有 separator，则切掉
    if (digitCount >= 3 && i >= 0 && (name.charAt(i) == '-' || name.charAt(i) == ' ' || name.charAt(i) == '#' || name.charAt(i) == '_')) {
        name = name.substring(0, i);
        name.trim();
    } else if (digitCount > 0 && i >= 0 && name.charAt(i) == '-') {
        // 如果是像 G10-1 这种，去掉尾部的 -1
        name = name.substring(0, i);
        name.trim();
    }
    return name;
}

String readValLine(WiFiClient* stream) {
    String line = "";
    unsigned long startMs = millis();
    while (stream->connected() || stream->available()) {
        if (millis() - startMs > 5000) { // 5秒超时
            break;
        }
        if (stream->available()) {
            char c = stream->read();
            if (c == '\n') {
                break;
            }
            if (c != '\r') {
                line += c;
            }
        } else {
            delay(1);
        }
    }
    line.trim();
    return line;
}
std::vector<String> g_descWrappedLines;
int g_descLastSatIndex = -1;
int g_descLastLang = -1;
uint32_t g_lastSatSelectTime = 0;
int g_descLabelAreaHeight = 20;

inline void wrapTextIntoLines(LGFX_Sprite* canvas, const String& text, int w, std::vector<String>& outLines) {
    TextUtils::wrapTextIntoLines(canvas, text, w, outLines);
}
inline String truncateUtf8Chars(const String& str, size_t maxChars) {
    return TextUtils::truncateUtf8(str, maxChars);
}
inline int drawWrappedText(LGFX_Sprite* canvas, String text, int x, int y, int w, int lineH, bool draw = true) {
    return TextUtils::drawWrappedText(canvas, text, x, y, w, lineH, draw);
}
inline void drawScrollingText(LGFX_Sprite* canvas, const char* text, int x, int y, int maxWidth, uint16_t color) {
    TextUtils::drawScrollingText(canvas, text, x, y, maxWidth, color);
}

struct WiFiDisconnectGuard {
    bool enabled;
    WiFiDisconnectGuard(bool en = true) : enabled(en) {}
    ~WiFiDisconnectGuard() {
        if (enabled) {
            if (appState != STATE_WIFI_SETUP) {
                LOG_I("APP", "Network task complete. Turning off WiFi to reclaim memory.");
                HalWifi::disconnect();
            }
            if (false)
            HalWifi::disconnect();
        }
    }
};

void tryLoadRecentLaunchCache();

// NVS 辅助：记录/检查/清除近期发射因内存碎片导致的待重启更新状态
static void markRecentLaunchPendingReboot() {
    Preferences prefs;
    if (prefs.begin("sat_app", false)) {
        prefs.putBool("pending_rl", true);
        prefs.end();
        LOG_I("APP", "[NVS] Flagged pending_rl=true for next boot.");
    }
}

static void clearRecentLaunchPendingReboot() {
    Preferences prefs;
    if (prefs.begin("sat_app", false)) {
        prefs.remove("pending_rl");
        prefs.end();
        LOG_I("APP", "[NVS] Cleared pending_rl flag.");
    }
}

static bool hasRecentLaunchPendingReboot() {
    Preferences prefs;
    if (prefs.begin("sat_app", true)) {
        bool val = prefs.getBool("pending_rl", false);
        prefs.end();
        return val;
    }
    return false;
}

void recentLaunchNetworkTaskImpl(bool shouldDisconnectWifi = true) {
    NetworkActiveGuard guard;
    PredictorTaskSuspendGuard predGuard;
    WiFiDisconnectGuard wifiGuard(shouldDisconnectWifi);
    recentLaunchDownloading = true;
    recentLaunchDownloadSuccess = false;
    recentLaunchErrorMsg = "";
    
    // 提前释放过境预测缓存与三级子列表缓存（联网同步完成后 predictorTask 会自动重新计算），立省 ~6KB 连续堆内存供 WiFi/lwIP 使用
    g_level3Objects.clear();
    g_level3Objects.shrink_to_fit();
    lockPassMutex();
    std::vector<PassEvent>().swap(recommendedPasses);
    std::vector<TreeItem>().swap(displayTree);
    lastPredictionBaseTime = 0;
    predictionsReady = false;
    unlockPassMutex();
    triggerPrediction = true;

    // 1. WiFi Connection
    if (!HalWifi::isConnected()) {
        recentLaunchErrorMsg = I18N::get(TXT_CONNECTING_WIFI);
        HalWifi::autoConnect();
        
        // If auto-connect with saved credentials failed or no credentials saved -> pop up WiFi setup screen
        if (!HalWifi::isConnected()) {
            if (HalWifi::getSavedNetworks().empty()) {
                recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "未找到已知WiFi，请配置" : "WiFi not found, please configure";
                recentLaunchDownloading = false;
                recentLaunchDownloadFinishedMs = millis();
                wifiGuard.enabled = false;
                HalWifi::disconnect();
                delay(50);
                if (appState != STATE_WIFI_SETUP && !HalWifi::isConnectAborted()) {
                    g_wifiSetupReturnState = STATE_SAT_SELECT;
                    appState = STATE_WIFI_SETUP;
                    wifi_setup_view.startScan();
                }
                return;
            } else {
                markRecentLaunchPendingReboot();
                recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "内存碎片，请重启设备" : "Low memory, please restart";
                recentLaunchDownloading = false;
                recentLaunchDownloadFinishedMs = millis();
                return;
            }
        }
    }
    
    // 2. Sync Time (NTP)
    // Pass gmtOffset_sec=0 to sync to UTC. getUnixTime() returns time() which is
    // affected by configTime()'s timezone offset. We always work in UTC internally.
    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "正在同步时间..." : "Syncing NTP time...";
    HalWifi::syncNTPTime(0);
    uint32_t ntpTime = HalWifi::getUnixTime();
    if (ntpTime > 0) {
        current_unix = ntpTime;
        g_timeSynced = true;
        LOG_I("RECENT_LAUNCH", "Time synced to UTC: %u", current_unix);
        lockPassMutex();
        lastPredictionBaseTime = 0;
        predictionsReady = false;
        unlockPassMutex();
        triggerPrediction = true;
    }
    
    // 3. Check local update timestamp to enforce 2-hour rate limiting
    bool success = false;
    bool usingCache = false;
    std::vector<RecentLaunchItem> tempLaunches;
    
    recentLaunchBypassed = false;
    
    uint32_t lastUpdate = 0;
    if (LittleFS.exists("/recent_last_update.txt")) {
        File timeFile = LittleFS.open("/recent_last_update.txt", "r");
        if (timeFile) {
            String timeStr = timeFile.readString();
            timeFile.close();
            timeStr.trim();
            lastUpdate = (uint32_t)timeStr.toInt();
        }
    }
    
    // Only apply 2-hour rate limiting for background auto-sync. Manual user keypress (manualWifiToggle) always forces fresh download.
    if (!manualWifiToggle && current_unix > 0 && lastUpdate > 0 && (current_unix - lastUpdate) < 7200 && LittleFS.exists("/json_recent_raw.jsonl")) {
        LOG_I("RECENT_LAUNCH", "Background auto-sync: Last update was %u sec ago (< 2h). Bypassing download.", (unsigned int)(current_unix - lastUpdate));
        success = true;
        recentLaunchBypassed = true;
    }
    
    if (!success) {
        recentLaunchErrorMsg = I18N::get(TXT_REFRESHING_GP);
        // 备份用户已勾选的批次 ID，并暂时释放内存中的旧近期发射列表（立省 ~10KB 堆内存，彻底消除 TCP 乱序队列 OOM 死锁）
        lockSatMutex();
        g_savedRecentLaunchSelBatchIds.clear();
        for (const auto& item : g_recentLaunches) {
            if (item.selected) {
                g_savedRecentLaunchSelBatchIds.push_back(item.batchId);
            }
        }
        std::vector<RecentLaunchItem>().swap(g_recentLaunches);
        unlockSatMutex();

        delay(200); // Give ESP32 stack and heap a brief breathing room to reclaim socket memory
        std::vector<RecentLaunchItem> dummy;
        int httpCode = 0;
        success = OrbitDataProvider::downloadRecentLaunches(dummy, &httpCode);
        if (success) {
            File timeFile = LittleFS.open("/recent_last_update.txt", "w", true);
            if (timeFile) {
                timeFile.print(current_unix);
                timeFile.close();
            }
        } else {
            // 下载失败时从本地快照恢复原有列表与勾选状态，确保界面数据不丢失
            std::vector<RecentLaunchItem> restored;
            if (OrbitDataProvider::loadRecentLaunchesMeta(restored) && !restored.empty()) {
                for (auto& item : restored) {
                    item.selected = false;
                    for (const auto& selId : g_savedRecentLaunchSelBatchIds) {
                        if (item.batchId == selId) {
                            item.selected = true;
                            break;
                        }
                    }
                }
                lockSatMutex();
                g_recentLaunches = std::move(restored);
                unlockSatMutex();
            }
            if (httpCode < 0) {
                if (httpCode == -100) {
                    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "存储空间错误" : "Storage Error";
                } else if (httpCode == -11) {
                    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "下载超时，请重试" : "Download Timeout";
                } else if (httpCode == -5) {
                    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "数据接收不完整" : "Incomplete Download";
                } else {
                    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "网络连接被拒绝" : "Connection Refused";
                }
            } else if (httpCode == 404) {
                recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "数据不存在(404)" : "ID Not Found";
            } else {
                recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? ("HTTP错误 " + String(httpCode)) : ("HTTP Error " + String(httpCode));
            }
        }
    }
    
    if (success) {
        clearRecentLaunchPendingReboot();
        recentLaunchDownloadSuccess = true;
        recentLaunchDownloading = false;
        recentLaunchDownloadFinishedMs = millis();
        recentLaunchErrorMsg = I18N::get(TXT_UPDATE_SUCCESS_CACHE);
        g_recentLaunchRefreshPending = true;
    } else {
        if (ESP.getMaxAllocHeap() < 3500 || ESP.getFreeHeap() < 9000) {
            markRecentLaunchPendingReboot();
            recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "内存碎片，请重启设备" : "Low memory, please restart";
        } else if (recentLaunchErrorMsg.length() == 0 || recentLaunchErrorMsg == I18N::get(TXT_REFRESHING_GP)) {
            recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "下载失败，请重试" : "Download Failed!";
        }
        LOG_I("RECENT_LAUNCH", "Celestrak GP fetch failed");
        recentLaunchDownloading = false;
        recentLaunchDownloadFinishedMs = millis();
    }
}

void recentLaunchNetworkTask(void* parameter) {
    recentLaunchNetworkTaskImpl();
    vTaskDelete(NULL);
}

void forceRefreshSingleSatTask(void* parameter) {
    int targetIdx = (int)(intptr_t)parameter;
    if (targetIdx < 0 || targetIdx >= NUM_SATELLITES) {
        vTaskDelete(NULL);
        return;
    }
    
    {
        NetworkActiveGuard guard;
        PredictorTaskSuspendGuard predGuard;
        WiFiDisconnectGuard wifiGuard;
        
        uint32_t targetId = g_satellites[targetIdx].noradId;
        LOG_I("APP", "Force refreshing TLE for sat index %d, norad %u", targetIdx, (unsigned int)targetId);
        
        if (g_satellites[targetIdx].opsStatus == 'D') {
            downloadErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "卫星已脱轨/再入，保留历史" : "Satellite Decayed (Offline)";
            downloadFinishedMs = millis();
            vTaskDelete(NULL);
            return;
        }
        
        bool wifiReady = true;
        // 提前释放过境预测缓存与三级子列表缓存（联网同步完成后 predictorTask 会自动重新计算），立省 ~6KB 连续堆内存供 WiFi/lwIP 使用
    g_level3Objects.clear();
    g_level3Objects.shrink_to_fit();
    lockPassMutex();
    std::vector<PassEvent>().swap(recommendedPasses);
    std::vector<TreeItem>().swap(displayTree);
    lastPredictionBaseTime = 0;
    predictionsReady = false;
    unlockPassMutex();
    triggerPrediction = true;

    // 1. WiFi Connection
        if (!HalWifi::isConnected()) {
            downloadErrorMsg = "Connecting WiFi...";
            if (!HalWifi::autoConnect()) {
                downloadErrorMsg = (HalWifi::getSavedNetworks().empty()) ? "No WiFi Configured!" : "WiFi Connect Failed!";
                wifiReady = false;
            }
        }
        
        if (wifiReady) {
            downloadErrorMsg = "Refreshing GP JSON...";
            TLEData new_tle;
            String fetchError = "";
            bool success = TLEUpdater::getTLE(targetId, new_tle, 0, nullptr, &fetchError);
            if (success && fetchError.length() == 0) {
                lockSatMutex();
                g_satellites[targetIdx].tle = new_tle;
                syncSatCalcAndCacheLocked(targetIdx);
                if (targetIdx >= NUM_BUILTIN_SATELLITES) {
                    if (new_tle.name.length() > 0) {
                        g_satellites[targetIdx].name = new_tle.name;
                    }
                    autoAssignIconAndColor(g_satellites[targetIdx].name, g_satellites[targetIdx].iconType, g_satellites[targetIdx].color);
                }
                unlockSatMutex();
                
                downloadErrorMsg = "Refresh Success!";
                
                lockPassMutex();
                predictionsReady = false;
                lastPredictionBaseTime = 0;
                unlockPassMutex();
                triggerPrediction = true;
            } else {
                if (fetchError.length() > 0) {
                    downloadErrorMsg = "Refresh Failed: " + fetchError;
                } else {
                    downloadErrorMsg = "Refresh Failed!";
                }
            }
        }
    } // All guards (wifiGuard, predGuard, guard) are safely destructed here!
    downloadFinishedMs = millis();
    vTaskDelete(NULL);
}

void downloadCustomSatTask(void* parameter) {
    int id = (int)(intptr_t)parameter;
    {
        NetworkActiveGuard guard;
        PredictorTaskSuspendGuard predGuard;
        
        bool wifiWasConnected = HalWifi::isConnected();
        bool wifiReady = true;
        
        if (!wifiWasConnected) {
            downloadErrorMsg = "Connecting WiFi...";
            if (!HalWifi::autoConnect()) {
                downloadErrorMsg = (HalWifi::getSavedNetworks().empty()) ? "No WiFi Configured!" : "WiFi Connect Failed!";
                wifiReady = false;
            }
        }
        
        if (wifiReady) {
            downloadErrorMsg = "Downloading GP JSON...";
            TLEData loaded_tle;
            String fetchError = "";
            bool success = TLEUpdater::getTLE(id, loaded_tle, 2 * 24 * 3600, nullptr, &fetchError);
            if (success && fetchError.length() == 0) {
                SatProfile p;
                p.noradId = id;
                p.name = loaded_tle.name;
                p.color = TFT_WHITE;
                p.baseScore = 0;
                p.stdMag = 3.0;
                p.selected = (getTotalSelectedSatelliteCount() < MAX_TOTAL_SELECTED_SATS);
                p.iconType = ICON_SATELLITE;
                p.tle = loaded_tle;
                p.description = "Custom added satellite.\n\n";
                p.type = SAT_TYPE_VISUAL;
                if (p.noradId == 57172 || p.name.indexOf("UMKA") != -1 || p.name.indexOf("RS40S") != -1) {
                    p.downlinkFreq = "437.625";
                    p.radioMode = "SSTV/BPSK";
                    p.type = SAT_TYPE_HAM;
                }
                autoAssignIconAndColor(p.name, p.iconType, p.color);
                
                bool exists = false;
                lockSatMutex();
                if (NUM_SATELLITES < MAX_SATELLITES) {
                    for (int i = 0; i < NUM_SATELLITES; i++) {
                        if (g_satellites[i].noradId == id) {
                            exists = true;
                            g_satellites[i].tle = loaded_tle;
                            syncSatCalcAndCacheLocked(i);
                            if (loaded_tle.name.length() > 0) {
                                g_satellites[i].name = loaded_tle.name;
                            }
                            if (g_satellites[i].noradId == 57172 || g_satellites[i].name.indexOf("UMKA") != -1 || g_satellites[i].name.indexOf("RS40S") != -1) {
                                g_satellites[i].downlinkFreq = "437.625";
                                g_satellites[i].radioMode = "SSTV/BPSK";
                                g_satellites[i].type = SAT_TYPE_HAM;
                            }
                            autoAssignIconAndColor(g_satellites[i].name, g_satellites[i].iconType, g_satellites[i].color);
                            break;
                        }
                    }
                    if (!exists) {
                        int newIdx = NUM_SATELLITES++;
                        g_satellites[newIdx] = p;
                        syncSatCalcAndCacheLocked(newIdx);
                    }
                }
                unlockSatMutex();
                
                if (!exists) {
                    saveCustomSatellites();
                    saveSelectedSatellites();
                }
                
                // 1. 优先尝试拉取全系统静态频段库 frequencies.json
                fetchFrequencies();
                
                // 2. 若静态库未收录，自动向 SatNOGS 开放 API (db.satnogs.org) 实时查询该卫星无线电频段
                for (int i = 0; i < NUM_SATELLITES; i++) {
                    if (g_satellites[i].noradId == id && g_satellites[i].downlinkFreq.length() == 0) {
                        String dl = "", ul = "", mode = "";
                        if (fetchSatNogsFrequency(id, dl, ul, mode)) {
                            lockSatMutex();
                            g_satellites[i].downlinkFreq = dl;
                            g_satellites[i].uplinkFreq = ul;
                            g_satellites[i].radioMode = mode;
                            if (g_satellites[i].type == SAT_TYPE_VISUAL) {
                                g_satellites[i].type = SAT_TYPE_HAM;
                            }
                            unlockSatMutex();
                            LOG_I("APP", "Fetched live SatNOGS radio specs for NORAD %d: %s MHz %s", id, dl.c_str(), mode.c_str());
                        }
                        break;
                    }
                }
                
                bool hasFreq = false;
                for (int i = 0; i < NUM_SATELLITES; i++) {
                    if (g_satellites[i].noradId == id && g_satellites[i].downlinkFreq.length() > 0) {
                        hasFreq = true;
                        break;
                    }
                }
                downloadErrorMsg = "Download Success!";
                noradInput = "";
                updateEncyclopediaFilteredList();
                
                lockPassMutex();
                predictionsReady = false;
                lastPredictionBaseTime = 0;
                unlockPassMutex();
                triggerPrediction = true;
            } else {
                if (fetchError.length() > 0) {
                    downloadErrorMsg = "Error: " + fetchError;
                } else {
                    downloadErrorMsg = "Error: Download failed.";
                }
            }
        }
        
        if (!wifiWasConnected && HalWifi::isConnected()) {
            LOG_I("APP", "Auto disconnecting WiFi after custom satellite download.");
            HalWifi::disconnect();
        }
        
        if (!wifiReady && !wifiWasConnected) {
            HalWifi::disconnect();
            delay(50);
            if (manualWifiToggle) {
                appState = STATE_WIFI_SETUP;
                wifi_setup_view.startScan();
            }
        }
    }
    
    isDownloadingCustom = false;
    vTaskDelete(NULL);
}

void networkTaskImpl(void* parameter) {
    NetworkActiveGuard guard;
    PredictorTaskSuspendGuard predGuard;
    WiFiDisconnectGuard wifiGuard;
    g_wifiConnecting = true;
    g_dataUpdating = false;
    
    String ssid = "";
    String pass = "";
    int32_t channel = 0;
    uint8_t bssid[6] = {0};
    bool hasBssid = false;
    bool shouldSave = false;
    
    if (parameter != NULL) {
        NetworkParams* params = (NetworkParams*)parameter;
        ssid = params->ssid;
        pass = params->pass;
        channel = params->channel;
        hasBssid = params->hasBssid;
        if (hasBssid) {
            memcpy(bssid, params->bssid, 6);
        }
        shouldSave = params->shouldSave;
        delete params;
        
        // 1. 手动指定网络发起连接
        HalWifi::begin(ssid.c_str(), pass.c_str(), channel, hasBssid ? bssid : nullptr);
    } else {
        auto savedList = HalWifi::getSavedNetworks();
        if (savedList.empty()) {
            LOG_I("APP", "No WiFi credentials found (first boot / new user). Entering setup mode for user configuration.");
            wifiGuard.enabled = false;
            if (appState != STATE_WIFI_SETUP && !HalWifi::isConnectAborted()) {
                HalWifi::disconnect();
                delay(50);
                g_wifiSetupReturnState = appState;
                appState = STATE_WIFI_SETUP;
                wifi_setup_view.startScan();
            }
            g_wifiConnecting = false;
            g_dataUpdating = false;
            g_timeSynced = true;
            triggerPrediction = true;
            return;
            wifiGuard.enabled = false;
            HalWifi::disconnect();
            delay(50);
            g_wifiSetupReturnState = appState;
            appState = STATE_WIFI_SETUP;
            wifi_setup_view.startScan();
            g_wifiConnecting = false;
            g_dataUpdating = false;
            g_timeSynced = true;
            triggerPrediction = true;
            return;
        }
        
        // 自动漫游连接最佳已知网络
        HalWifi::autoConnect();
    }
    
    if (!HalWifi::isConnected()) {
        LOG_I("APP", "WiFi connection failed. Entering setup mode for user configuration.");
        if (appState == STATE_SAT_SELECT) {
            downloadErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "未找到已知WiFi，请配置" : "WiFi not found, please configure";
            downloadFinishedMs = millis();
        }
        g_wifiConnecting = false;
        g_dataUpdating = false;
        g_timeSynced = true;
        triggerPrediction = true;

        wifiGuard.enabled = false;
        if (appState != STATE_WIFI_SETUP && !HalWifi::isConnectAborted()) {
            HalWifi::disconnect(); // 失败后在此彻底关闭驱动并进入 WIFI_OFF，释放射频与协议栈内存
            delay(50);
            g_wifiSetupReturnState = appState;
            appState = STATE_WIFI_SETUP;
            wifi_setup_view.startScan();
        }
        return;
        delay(50);

        // 检测不到可连接的 WiFi 时自动弹出网络配置界面供用户选择是否连接
        g_wifiSetupReturnState = appState;
        appState = STATE_WIFI_SETUP;
        wifi_setup_view.startScan();
        return;
    }
    
    if (HalWifi::isConnected() && shouldSave && ssid.length() > 0) {
        HalWifi::saveCredentials(ssid, pass, channel);
    }
    
    if (HalWifi::isConnected()) {
        g_wifiConnecting = false;
        g_dataUpdating = true;
        
        if (appState == STATE_SAT_SELECT) {
            downloadErrorMsg = "WiFi Connected! Syncing time...";
        }
        
        // 检查是否是首次成功联网
        Preferences syncPrefs;
        syncPrefs.begin("sat_app", true);
        bool firstSyncDone = syncPrefs.getBool("first_sync_done", false);
        syncPrefs.end();

        // 检查是否是首次成功联网，或者是否有未完成的近期发射更新请求（因重启恢复）
        bool pendingRl = hasRecentLaunchPendingReboot();

        // 仅在首次成功联网（新用户初始化），或者重启自动续传，或者用户在近期发射页手动点击更新时，才更新近期发射列表
        if (!firstSyncDone || pendingRl || recentLaunchDownloading) {
            LOG_I("APP", "[RECENT_LAUNCH] %s: syncing recent launches...", 
                  pendingRl ? "Reboot auto-resume pending update" : (!firstSyncDone ? "First-time network boot" : "Manual user refresh"));
            if (appState == STATE_SAT_SELECT) {
                downloadErrorMsg = pendingRl ? 
                    ((I18N::getLanguage() == LANG_ZH) ? "重启恢复: 正在更新近期发射..." : "Reboot recovery: updating recent launches...") :
                    (!firstSyncDone ? 
                        ((I18N::getLanguage() == LANG_ZH) ? "初次配置: 正在同步近期发射..." : "First sync: downloading recent launches...") :
                        ((I18N::getLanguage() == LANG_ZH) ? "正在同步近期发射..." : "Downloading recent launches..."));
            }
            recentLaunchNetworkTaskImpl(false); // 不断开 WiFi，优先在最纯净内存下完成 Recent Launch 流式下载
            if (recentLaunchDownloadSuccess) {
                clearRecentLaunchPendingReboot();
                // 标记 g_recentLaunchRefreshPending 已在 recentLaunchNetworkTaskImpl 内置位，待网络任务结束关闭 WiFi 后由主循环安全解析
                LOG_I("APP", "[RECENT_LAUNCH] Pending reboot update downloaded successfully! Queued for post-WiFi parse.");
            }
        } else {
            LOG_I("APP", "[RECENT_LAUNCH] Subsequent boot: skipped auto-sync (manual refresh required).");
        }
        
        // 2. Fetch NTP (UTC, gmtOffset_sec=0 ensures time() returns UTC)
        HalWifi::syncNTPTime(0);
        
        // 3. Update time
        uint32_t ntpTime = HalWifi::getUnixTime();
        if (ntpTime > 0) {
            current_unix = ntpTime;
            g_timeSynced = true;
            LOG_I("APP", "Time synced to UTC: %u", current_unix);
            lockPassMutex();
            lastPredictionBaseTime = 0;
            predictionsReady = false;
            unlockPassMutex();
            // 注意：不要在此处触发过境推算，待后续 TLE 更新全部完成且 WiFi 断开后（第1855行）再统一触发
        }

        if (appState == STATE_SAT_SELECT) {
            downloadErrorMsg = "WiFi Connected! Syncing GP JSONs...";
        }

        // 4. Fetch TLEs — Two-phase approach:
        //    Phase A: Read all fresh caches (no network needed)
        //    Phase B: Batch-fetch stale/missing ones in a SINGLE HTTP request
        bool updated = false;
        bool anyFetchFailed = false;
        String firstFetchError = "";
        uint32_t maxAge = manualWifiToggle ? 0 : (2 * 24 * 3600);
        uint32_t now = HalWifi::getUnixTime();

        if (appState == STATE_SAT_SELECT) {
            downloadErrorMsg = "Checking GP cache...";
        }

        // Phase A: determine which satellites need a network fetch
        std::vector<int>      staleIdx;   // indices into g_satellites
        std::vector<uint32_t> staleIds;   // NORAD IDs to batch-fetch

        for (int i = 0; i < NUM_SATELLITES; i++) {
            uint32_t noradId = g_satellites[i].noradId;
            if (g_satellites[i].type == SAT_TYPE_GEO_TV || g_satellites[i].type == SAT_TYPE_DEEP_SPACE || g_satellites[i].opsStatus == 'D') {
                // GEO broadcast satellites, Deep Space probes, and Decayed/Deorbited satellites skip CelesTrak GP queries
                continue;
            }
            if (noradId == 50463) {
                // JWST uses hardcoded TLE — no network needed
                TLEData wTle = TLEManager::getJWST_TLE();
                lockSatMutex();
                g_satellites[i].tle  = wTle;
                syncSatCalcAndCacheLocked(i);
                unlockSatMutex();
                updated = true;
                continue;
            }
            if (noradId == 100532) {
                // NGRST (Roman) uses hardcoded TLE — no network needed
                TLEData rTle = TLEManager::getNGRST_TLE();
                lockSatMutex();
                g_satellites[i].tle  = rTle;
                syncSatCalcAndCacheLocked(i);
                unlockSatMutex();
                updated = true;
                continue;
            }
            if (noradId == 34937) {
                // Herschel uses hardcoded TLE — no network needed
                TLEData hTle = TLEManager::getHerschel_TLE();
                lockSatMutex();
                g_satellites[i].tle  = hTle;
                syncSatCalcAndCacheLocked(i);
                unlockSatMutex();
                updated = true;
                continue;
            }

            TLEData cached;
            uint32_t cacheTime = 0;
            bool hasCache = TLEUpdater::loadFromCachePublic(noradId, cached, cacheTime);

            if (hasCache && now > 0 && !manualWifiToggle) {
                uint32_t tleEpoch = TLEUpdater::parseTleEpochPublic(cached.line1);
                uint32_t tleAge = (tleEpoch > 0 && now >= tleEpoch) ? (now - tleEpoch) : 0;
                uint32_t cacheAge = (cacheTime > 0 && now >= cacheTime) ? (now - cacheTime) : tleAge;

                if (cacheAge < maxAge && tleAge < (2 * 24 * 3600)) {
                    // Cache and TLE epoch are both fresh — use cache directly
                    lockSatMutex();
                    g_satellites[i].tle  = cached;
                    syncSatCalcAndCacheLocked(i);
                    unlockSatMutex();
                    continue;
                }
            }

            staleIdx.push_back(i);
            staleIds.push_back(noradId);
        }

        // Phase B: fetch stale/missing satellites via plain HTTP with 300ms throttle interval
        if (!staleIdx.empty()) {
            int totalStale = (int)staleIdx.size();
            LOG_I("APP", "Fetching %d stale satellites via HTTP (300ms throttled, shared socket)...", totalStale);
            WiFiClient sharedClient;
            
            for (int k = 0; k < totalStale; k++) {
                if (!HalWifi::isConnected() || appState == STATE_WIFI_SETUP || HalWifi::isConnectAborted()) break;
                int i = staleIdx[k];
                uint32_t noradId = g_satellites[i].noradId;
                
                if (appState == STATE_SAT_SELECT) {
                    char progBuf[64];
                    sprintf(progBuf, "Syncing GP JSONs (%d/%d)...", k + 1, totalStale);
                    downloadErrorMsg = progBuf;
                }
                
                OrbitRecord rec;
                int httpCode = 0;
                if (OrbitDataProvider::loadByCatalogNumber(noradId, rec, true, &sharedClient, &httpCode)) {
                    TLEData newTle;
                    newTle.name = rec.name;
                    newTle.baseScore = g_satellites[i].baseScore;
                    SGP4Calc::buildPseudoTle(rec, newTle.line1, newTle.line2);
                    TLEUpdater::saveToCache(noradId, newTle, now);

                    lockSatMutex();
                    g_satellites[i].tle = newTle;
                    syncSatCalcAndCacheLocked(i);
                    if (i >= NUM_BUILTIN_SATELLITES && newTle.name.length() > 0) {
                        g_satellites[i].name = newTle.name;
                        autoAssignIconAndColor(g_satellites[i].name, g_satellites[i].iconType, g_satellites[i].color);
                    }
                    unlockSatMutex();
                    updated = true;
                } else {
                    anyFetchFailed = true;
                    if (firstFetchError.length() == 0) {
                        firstFetchError = (httpCode < 0) ? "Connection Refused" : ("HTTP " + String(httpCode));
                    }
                    // Refresh timestamp of existing cache (if any) to prevent infinite retry on next boot.
                    // If no cache exists, save a 404 failure record so we don't query CelesTrak again for 7 days!
                    TLEData cached;
                    uint32_t cacheTime = 0;
                    if (TLEUpdater::loadFromCachePublic(noradId, cached, cacheTime)) {
                        TLEUpdater::saveToCache(noradId, cached, now);
                    } else if (httpCode == 404) {
                        TLEData failTle;
                        failTle.name = g_satellites[i].name;
                        failTle.line1 = "404 NOT FOUND";
                        failTle.line2 = "404 NOT FOUND";
                        TLEUpdater::saveToCache(noradId, failTle, now);
                        LOG_I("APP", "Saved 404 failure cache for NORAD %u to suppress redundant queries on future boots.", noradId);
                    }

                    // 核心熔断机制：一旦发生网络断开、拒连或被 CelesTrak 限流封控，立即中止后续所有请求！
                    if (httpCode < 0 || httpCode == 429 || httpCode == 403) {
                        LOG_W("APP", "Aborting CelesTrak queries early (Error: %d). Suppressed remaining %d queries.", 
                              httpCode, totalStale - k - 1);
                        break;
                    }
                }
                vTaskDelay(pdMS_TO_TICKS(300)); // 300ms delay to prevent CelesTrak WAF/rate-limiting
            }
            sharedClient.stop();
        }

        // 3.5 仅在本地无频率缓存或首次全量同步时拉取，杜绝每次刷新被国外 DNS 阻塞卡死 28 秒
        if (!LittleFS.exists("/frequencies.json") || !firstSyncDone) {
            if (appState == STATE_SAT_SELECT) {
                downloadErrorMsg = "Syncing frequencies...";
            }
            fetchFrequencies();
        }

        // 3.6 同步 NOAA 空间天气 Kp 地磁指数 (微型请求，超时仅 3 秒，失败静默保留原值)
        SpaceWeatherManager::getInstance().syncFromNetwork();
        
        if (updated) {
            LOG_I("APP", "TLE Data is ready and models updated!");
            
            // Rerun predictor with new data
            lockPassMutex();
            predictionsReady = false;
            lastPredictionBaseTime = 0; // 缓存失效
            unlockPassMutex();
            triggerPrediction = true;
            
            if (appState == STATE_SAT_SELECT) {
                if (anyFetchFailed) {
                    downloadErrorMsg = "Updated with errors: " + firstFetchError;
                } else {
                    downloadErrorMsg = "GP JSONs & Frequencies Updated!";
                }
            }
        } else {
            if (appState == STATE_SAT_SELECT) {
                if (anyFetchFailed) {
                    downloadErrorMsg = "Update Failed: " + firstFetchError;
                } else {
                    downloadErrorMsg = "Frequencies Updated! GP Data is fresh.";
                }
            }
        }
        if (!firstSyncDone) {
            Preferences pWrite;
            pWrite.begin("sat_app", false);
            pWrite.putBool("first_sync_done", true);
            pWrite.end();
            LOG_I("APP", "[FIRST_BOOT] First network sync completed and marked in NVS.");
        }
        // 无论何种模式，数据同步任务执行完毕后均关闭 WiFi，彻底释放硬件驱动与内存给系统堆
        LOG_I("APP", "Network tasks complete. Turning off WiFi to save power and free memory.");
        HalWifi::disconnect();
    }
    
    vTaskDelay(pdMS_TO_TICKS(250)); // Allow LwIP sockets and TCP buffers to be fully reclaimed by ESP32 heap
    g_wifiConnecting = false;
    g_timeSynced = true; // Fallback to allow offline mock calculations if WiFi failed/finished
    triggerPrediction = true; // Wake up the prediction loop immediately
    downloadFinishedMs = millis();
}

void networkTask(void* parameter) {
    networkTaskImpl(parameter);
    vTaskDelete(NULL);
}

void tryLoadRecentLaunchCache() {
    std::vector<RecentLaunchItem> tempLaunches;
    
    // 1. 方案一：优先从极速二进制快照恢复（耗时 < 5ms，开机极速秒过）
    if (OrbitDataProvider::loadRecentLaunchesMeta(tempLaunches) && !tempLaunches.empty()) {
        bool needsTleUpgrade = false;
        if (tempLaunches[0].repTLE.line1.length() < 14 && LittleFS.exists("/json_recent_raw.jsonl")) {
            needsTleUpgrade = true;
        }
        if (!needsTleUpgrade) {
            lockSatMutex();
            g_recentLaunches = std::move(tempLaunches);
            unlockSatMutex();
            recentLaunchDownloadSuccess = false;
            recentLaunchSelectedIndex = 0;
            recentLaunchErrorMsg = "";
            LOG_I("RECENT_LAUNCH", "Fast boot: Loaded %d launches from meta snapshot!", (int)g_recentLaunches.size());
            return;
        }
        LOG_I("RECENT_LAUNCH", "Meta snapshot lacks repTLE. Upgrading to v2 from local raw JSONL once...");
    }
    
    // 2. 若快照未命中，回退到从原始 JSONL 缓存文件执行单趟流式极速解析
    if (!LittleFS.exists("/json_recent_raw.jsonl")) {
        LOG_I("RECENT_LAUNCH", "No local cache JSONL file found.");
        return;
    }
    
    std::vector<std::vector<float>> rawPhases;
    if (OrbitDataProvider::loadRecentLaunchesFromCache(tempLaunches, &rawPhases) && !tempLaunches.empty()) {
        // 单趟解析完成：直接传入各批次相位数据计算编队与聚类，无需重复打开或二次解析文件
        calculateFormationsForItems(tempLaunches, &rawPhases);
        
        // 按照发射批次年份和序号降序排序
        std::sort(tempLaunches.begin(), tempLaunches.end(), [](const RecentLaunchItem& a, const RecentLaunchItem& b) {
            auto getTrueYearAndNum = [](const String& id) -> std::pair<int, int> {
                if (id.length() < 5) return {0, 0};
                int yr = id.substring(0, 2).toInt();
                int trueYr = (yr >= 50) ? (1900 + yr) : (2000 + yr);
                int num = id.substring(2).toInt();
                return {trueYr, num};
            };
            auto valA = getTrueYearAndNum(a.batchId);
            auto valB = getTrueYearAndNum(b.batchId);
            if (valA.first != valB.first) {
                return valA.first > valB.first;
            }
            return valA.second > valB.second;
        });
        
        // 保存排好序的高速快照，供下次开机毫秒级秒开
        OrbitDataProvider::saveRecentLaunchesMeta(tempLaunches);
        
        lockSatMutex();
        g_recentLaunches = std::move(tempLaunches);
        unlockSatMutex();
        recentLaunchDownloadSuccess = false;
        recentLaunchSelectedIndex = 0;
        recentLaunchErrorMsg = "";
        LOG_I("RECENT_LAUNCH", "Loaded %d launches from local cache and created meta snapshot.", (int)g_recentLaunches.size());
    } else {
        LOG_I("RECENT_LAUNCH", "Failed to parse local cache JSONL.");
    }
}

void saveSatelliteRadioConfig(int noradId, const String& freq, const String& mode) {
    Preferences prefs;
    if (prefs.begin("sat_radio", false)) {
        prefs.putString(("f_" + String(noradId)).c_str(), freq);
        prefs.putString(("m_" + String(noradId)).c_str(), mode);
        prefs.end();
    }
}

void loadSatelliteRadioConfig(int noradId, String& outFreq, String& outMode) {
    Preferences prefs;
    if (prefs.begin("sat_radio", true)) {
        outFreq = prefs.getString(("f_" + String(noradId)).c_str(), "");
        outMode = prefs.getString(("m_" + String(noradId)).c_str(), "");
        prefs.end();
    }
}

void saveCustomSatellites() {
    Preferences prefs;
    prefs.begin("satellites", false);
    String idList = "";
    for (int i = NUM_BUILTIN_SATELLITES; i < NUM_SATELLITES; i++) {
        idList += String(g_satellites[i].noradId);
        if (i < NUM_SATELLITES - 1) idList += ",";
        if (g_satellites[i].downlinkFreq.length() > 0) {
            saveSatelliteRadioConfig(g_satellites[i].noradId, g_satellites[i].downlinkFreq, g_satellites[i].radioMode);
        }
    }
    prefs.putString("customIds", idList);
    prefs.end();
}

void saveSelectedSatellites() {
    Preferences prefs;
    if (!prefs.begin("satellites", false)) {
        LOG_W("APP", "[SAT_PREFS] Failed to open preferences for saving selections");
        return;
    }
    String idList = "";
    bool first = true;
    lockSatMutex();
    for (int i = 0; i < NUM_SATELLITES; i++) {
        if (g_satellites[i].selected) {
            if (!first) idList += ",";
            idList += String(g_satellites[i].noradId);
            first = false;
        }
    }
    unlockSatMutex();
    prefs.putString("selIds", idList);
    prefs.end();
    LOG_I("APP", "[SAT_PREFS] Saved selected satellites to NVS: [%s]", idList.c_str());
}

void loadSelectedSatellites() {
    Preferences prefs;
    if (!prefs.begin("satellites", true)) {
        return;
    }
    if (!prefs.isKey("selIds")) {
        prefs.end();
        LOG_I("APP", "[SAT_PREFS] No user selection found in NVS. Keeping built-in defaults.");
        return;
    }
    String selIds = prefs.getString("selIds", "");
    prefs.end();

    if (selIds.length() == 0) {
        LOG_I("APP", "[SAT_PREFS] Saved user selection is empty.");
        lockSatMutex();
        for (int i = 0; i < NUM_SATELLITES; i++) {
            g_satellites[i].selected = false;
        }
        unlockSatMutex();
        return;
    }

    std::vector<int> targetIds;
    int start = 0;
    int end = selIds.indexOf(',');
    while (start < selIds.length()) {
        String idStr = (end == -1) ? selIds.substring(start) : selIds.substring(start, end);
        int id = idStr.toInt();
        if (id > 0) targetIds.push_back(id);
        if (end == -1) break;
        start = end + 1;
        end = selIds.indexOf(',', start);
    }

    if (targetIds.empty()) return;

    int matchedCount = 0;
    lockSatMutex();
    for (int i = 0; i < NUM_SATELLITES; i++) {
        bool found = false;
        if (matchedCount < MAX_TOTAL_SELECTED_SATS) {
            for (int targetId : targetIds) {
                if (g_satellites[i].noradId == targetId) {
                    found = true;
                    break;
                }
            }
        }
        g_satellites[i].selected = found;
        if (found) matchedCount++;
    }
    unlockSatMutex();

    LOG_I("APP", "[SAT_PREFS] Loaded %d selected satellites from NVS (matched %d/%d).",
          (int)targetIds.size(), matchedCount, NUM_SATELLITES);
}

volatile bool g_isFastForwarding = false;
volatile bool g_imuSamplingEnabled = true; // 控制 IMU 是否采样，替代危险的 vTaskSuspend

void imuTask(void* pvParameters) {
    TickType_t xLastWakeTime = xTaskGetTickCount();
    while (true) {
        TickType_t xFrequency = pdMS_TO_TICKS(10); // 恒定 100Hz 高速采样，保证极佳的跟手性
        if (g_imuSamplingEnabled && attitude) {
            attitude->update(); // attitude->update() 内部已包含 _imu->update()
        }
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

volatile bool g_loadingFinished = false;
volatile int g_loadingProgress = 18;

// 彻底解决多核无锁操作 Arduino String 导致的野指针/堆破坏 (Heap Corruption / Panic [4])
static portMUX_TYPE s_loadingStatusMux = portMUX_INITIALIZER_UNLOCKED;
static char s_loadingStatusBuf[64] = "";

void setLoadingStatusText(const char* txt) {
    if (!txt) return;
    portENTER_CRITICAL(&s_loadingStatusMux);
    strlcpy(s_loadingStatusBuf, txt, sizeof(s_loadingStatusBuf));
    portEXIT_CRITICAL(&s_loadingStatusMux);
}

void setLoadingStatusText(const String& txt) {
    setLoadingStatusText(txt.c_str());
}

void getLoadingStatusText(char* outBuf, size_t maxLen) {
    if (!outBuf || maxLen == 0) return;
    portENTER_CRITICAL(&s_loadingStatusMux);
    strlcpy(outBuf, s_loadingStatusBuf, maxLen);
    portEXIT_CRITICAL(&s_loadingStatusMux);
}

void drawStartupScreen(int progressPercentage, bool showLangSelect = false, int selectedLangIndex = 0) {
    StartupView::draw(progressPercentage, showLangSelect, selectedLangIndex);
}

void drawLangSelectDialog(LGFX_Sprite* canvas) {
    DialogViews::drawLangSelectDialog(canvas, langSelectedIndex);
}

void setup() {
    if (!g_satMutex) {
        g_satMutex = xSemaphoreCreateMutex();
    }
    if (!g_passMutex) {
        g_passMutex = xSemaphoreCreateMutex();
    }
    if (!g_i2cBusMutex) {
        g_i2cBusMutex = xSemaphoreCreateMutex();
    }
    
    Serial.begin(115200);
    // Remove the 4 second delay to boot instantly
    LOG_I("APP", "\n\n--- SkyCompass Satellite: Phase 4 ---");

    esp_reset_reason_t resetReason = esp_reset_reason();
    const char* resetDesc = "UNKNOWN";
    switch (resetReason) {
        case ESP_RST_POWERON:   resetDesc = "POWERON (Normal Power On / Cold Boot)"; break;
        case ESP_RST_EXT:       resetDesc = "EXT_PIN (Reset via USB DTR/RTS or external reset pin)"; break;
        case ESP_RST_SW:        resetDesc = "SW_RESET (Software restart via esp_restart)"; break;
        case ESP_RST_PANIC:     resetDesc = "PANIC (Guru Meditation Error / Software crash / Exception)"; break;
        case ESP_RST_INT_WDT:   resetDesc = "INT_WDT (Interrupt watchdog timeout)"; break;
        case ESP_RST_TASK_WDT:  resetDesc = "TASK_WDT (Task watchdog timeout)"; break;
        case ESP_RST_WDT:       resetDesc = "OTHER_WDT (Watchdog timer reset)"; break;
        case ESP_RST_DEEPSLEEP: resetDesc = "DEEPSLEEP (Woke up from deep sleep)"; break;
        case ESP_RST_BROWNOUT:  resetDesc = "BROWNOUT (Power dip / Voltage drop detected)"; break;
        case ESP_RST_SDIO:      resetDesc = "SDIO (Reset over SDIO)"; break;
        default: break;
    }
    LOG_I("APP", "[SYSTEM] Boot Reset Reason: [%d] %s", (int)resetReason, resetDesc);
    LOG_I("APP", "[SYSTEM] Initial Heap: Free %u bytes, MaxBlock %u bytes", 
          (unsigned int)ESP.getFreeHeap(), (unsigned int)ESP.getMaxAllocHeap());

    auto cfg = M5.config();
    cfg.internal_spk = true; // 启用内部扬声器功放，支持阿波罗 Quindar Tone 与空间下行信标音
    cfg.internal_mic = false; // 禁用麦克风电路
    M5Cardputer.begin(cfg, true);
    SpaceAudio::begin();
    SantaTracker::init();
    I18N::begin();
    SpaceWeatherManager::getInstance().begin();
    M5Cardputer.Display.setBrightness(currentBrightness);
    
    earth_renderer = new EarthRenderer(&M5Cardputer.Display);
    earth_renderer->begin();

    // 在系统刚开机、SRAM 最整齐无碎片的黄金时刻，预分配 WiFi STA 驱动与 DMA 缓冲区并立即休眠
    HalWifi::preinit();

    // 检查是否为首次开机（无硬件配置记录）
    HardwareConfig::getInstance().load();
    if (!HardwareConfig::getInstance().isConfigured()) {
        LOG_I("APP", "[HW] First boot detected (unconfigured). Launching Hardware Setup Wizard...");
        appState = STATE_HW_WIZARD;
        hardware_wizard.reset();
    }

    // Draw initial loading screen instantly to avoid black screen during setup
    drawStartupScreen(5);

    // Initialize IMU
    if (imu && imu->begin()) {
        attitude = new AttitudeEstimator(imu);
        attitude->begin();
        LOG_I("APP", "IMU Initialized");
        
        // Spawn high-precision background IMU sampling task on Core 0 (I2C reading & sensor fusion integration)
        // Fixed at 100Hz to prevent step sizes from fluctuating during heavy 3D rendering on Core 1
        xTaskCreatePinnedToCore(
            imuTask,
            "ImuTask",
            4096,
            NULL,
            3, // High priority
            &imuTaskHandle,  // Save handle so we can suspend during Grove bus probing
            0  // Pinned to Core 0
        );
    }
    
    // Reset loader state
    g_loadingFinished = false;
    g_loadingProgress = 5;
    
    // Spawn background loader task on Core 0 to parse TLEs off the UI thread
    xTaskCreatePinnedToCore(
        [](void* p) {
            // Curated satellites data initialization
            NUM_BUILTIN_SATELLITES = Encyclopedia::getEntryCount();
            if (NUM_BUILTIN_SATELLITES > MAX_SATELLITES - 10) {
                NUM_BUILTIN_SATELLITES = MAX_SATELLITES - 10;
            }
            NUM_SATELLITES = NUM_BUILTIN_SATELLITES;
            
            const EncyclopediaEntry* entries = Encyclopedia::getEntries();
            for (int i = 0; i < NUM_BUILTIN_SATELLITES; i++) {
                g_satellites[i].noradId = entries[i].norad;
                g_satellites[i].name = entries[i].name;
                g_satellites[i].color = entries[i].color;
                g_satellites[i].baseScore = entries[i].baseScore;
                g_satellites[i].stdMag = entries[i].stdMag;
                g_satellites[i].selected = entries[i].defaultSelected;
                g_satellites[i].iconType = entries[i].icon;
                g_satellites[i].description = entries[i].description_en;
                g_satellites[i].downlinkFreq = entries[i].downlinkFreq;
                g_satellites[i].radioMode = entries[i].radioMode;
                g_satellites[i].uplinkFreq = entries[i].uplinkFreq;
                g_satellites[i].tone = entries[i].tone;
                g_satellites[i].type = entries[i].type;
                g_satellites[i].opsStatus = entries[i].opsStatus;
            }

            // -----------------------------------------------------------------
            // 精准定向硬件外设初始化（由 HardwareConfig 动态驱动，彻底消除引脚争抢）
            // -----------------------------------------------------------------
            auto& hw = HardwareConfig::getInstance();
            hw.load();

            // 若配置了任何机身 Grove 或外部扩展外设，显式开启 Cardputer 外部 5V 升压供电总线
            if (hw.isEnabled(HW_MOD_CAP_LORA1262) || hw.isEnabled(HW_MOD_UNIT_GPSV11) || 
                hw.isEnabled(HW_MOD_CHAIN_MONO) || hw.isEnabled(HW_MOD_UNIT_8SERVOS)) {
                LOG_I("APP", "[HW] Enabling external 5V power bus for Grove/Cap peripherals...");
                M5Cardputer.Power.setExtOutput(true);
                delay(25); // 留出外部外设上电启动及电压稳定时间 (25ms 满足电气规格，省 35ms)
            }

            // 1. GNSS 模块定向点火
            if (hw.isEnabled(HW_MOD_CAP_LORA1262)) {
                LOG_I("APP", "[HW] Cap LoRa-1262 GNSS selected. Starting GNSS on RX=15, TX=13...");
                gnss->begin(15, 13, 115200);
                pos_manager = new PositionManager(gnss);
                pos_manager->begin();

                // 1.1 Cap LoRa-1262 射频芯片 (SX1262) 初始化
                LOG_I("APP", "[HW] Cap LoRa-1262 RF selected. Initializing RadioManager...");
                RadioManager::getInstance().init();
            } else if (hw.isEnabled(HW_MOD_UNIT_GPSV11)) {
                LOG_I("APP", "[HW] Unit GPS v1.1 selected. Starting GNSS on Grove port (RX=1, TX=2)...");
                gnss->begin(1, 2, 115200);
                pos_manager = new PositionManager(gnss);
                pos_manager->begin();
            } else {
                LOG_I("APP", "[HW] No GNSS module configured. Running in standalone cached/manual position mode.");
                pos_manager = new PositionManager(nullptr);
                pos_manager->begin();
                if (gnss) gnss->disable();
            }

            // 2. Unit 8Servos 浑仪云台舵机初始化
            if (hw.isEnabled(HW_MOD_UNIT_8SERVOS)) {
                g_imuSamplingEnabled = false;
                delay(15);
                
                if (hw.isEnabled(HW_MOD_CAP_LORA1262)) {
                    // 确保 Cap 上的 IO 扩展芯片使能供电 (PI4IOE5V6408)
                    uint8_t addrs[] = {0x43, 0x44};
                    for (uint8_t addr : addrs) {
                        if (M5.In_I2C.writeRegister8(addr, 0x07, 0x00, 100000)) {
                            M5.In_I2C.writeRegister8(addr, 0x03, 0xFF, 100000);
                            M5.In_I2C.writeRegister8(addr, 0x05, 0xFF, 100000);
                        }
                    }
                    delay(30);
                    // 按用户硬件配置：有 Cap 时，严格分配至 Cap 上的 HY2.0-4P 扩展口 (M5.In_I2C: SDA=8, SCL=9)
                    LOG_I("APP", "[HW] Initializing 3-axis Gimbal on Cap HY2.0 port (SDA=8, SCL=9, 100kHz)...");
                    gimbal.begin(&Wire, 8, 9, 100000);
                } else {
                    // 按用户硬件配置：无 Cap 时，严格分配至机身侧面 Grove 接口 (Wire: SDA=2, SCL=1)
                    LOG_I("APP", "[HW] Initializing 3-axis Gimbal on Body Grove port (Wire: SDA=2, SCL=1, 100kHz)...");
                    gimbal.begin(&Wire, 2, 1, 100000);
                }
                
                g_imuSamplingEnabled = true;
            } else {
                LOG_I("APP", "[HW] Unit 8Servos is disabled.");
            }

            // 3. Chain Mono 8x8 像素副屏初始化
            if (hw.isEnabled(HW_MOD_CHAIN_MONO)) {
                LOG_I("APP", "[HW] Initializing Chain Mono on Body Grove port (115200)...");
                
                g_imuSamplingEnabled = false;
                delay(15);
                
                uint16_t device_nums = 0;
                // Cardputer Grove 口标准 UART 线序: Pin1(G1)=外设TX -> RX=1, Pin2(G2)=外设RX -> TX=2
                // 备用线序: RX=2, TX=1 (应对交叉线或特殊固件)
                const int pinPairs[2][2] = {{1, 2}, {2, 1}};
                bool detected = false;
                
                for (int p = 0; p < 2; p++) {
                    int rxPin = pinPairs[p][0];
                    int txPin = pinPairs[p][1];
                    M5Chain.begin(&Serial2, 115200, rxPin, txPin);
                    delay(15);
                    
                    if (M5Chain.getDeviceNum(&device_nums, 35) == CHAIN_OK && device_nums > 0) {
                        LOG_I("APP", "[HW] Chain Mono detected on Grove (RX=%d, TX=%d)! Devices: %d", rxPin, txPin, device_nums);
                        detected = true;
                        break;
                    }
                    Serial2.end();
                }
                
                if (detected) {
                    device_info_t *infos = (device_info_t *)malloc(sizeof(device_info_t) * device_nums);
                    if (infos != nullptr) {
                        memset(infos, 0, sizeof(device_info_t) * device_nums);
                        device_list_t devices;
                        devices.count = device_nums;
                        devices.devices = infos;
                        if (M5Chain.getDeviceList(&devices, 100)) {
                            for (uint8_t i = 0; i < devices.count; i++) {
                                if (devices.devices[i].device_type == CHAIN_MONO_TYPE_CODE) {
                                    mono_id = devices.devices[i].id;
                                    isMonoInitialized = true;
                                    break;
                                }
                            }
                        }
                        free(infos);
                    }
                    if (isMonoInitialized) {
                        M5Chain.setMonoMode(mono_id, MONO_PIXEL_MODE, &operation_status);
                        M5Chain.setMonoRotation(mono_id, MONO_ROTATION_0, &operation_status);
                        M5Chain.setMonoBrightness(mono_id, MONO_BRIGHTNESS_LEVEL_7, &operation_status);
                        M5Chain.setMonoClear(mono_id, &operation_status);
                        LOG_I("APP", "[HW] Chain Mono configured successfully (ID=%d).", mono_id);
                    }
                } else {
                    LOG_W("APP", "[HW] Chain Mono not responding on Grove port. Make sure cable is in 'IN' port (NOT 'OUT') and firmly seated.");
                    Serial2.end();
                }
                
                g_imuSamplingEnabled = true;
            } else {
                isMonoInitialized = false;
            }  
            
            Language currL = I18N::getLanguage();
            setLoadingStatusText((currL == LANG_ZH) ? "初始化传感器与外设..." : ((currL == LANG_JA) ? "センサー・外来機器の初期化中..." : ((currL == LANG_ES) ? "Inicializando sensores..." : "Initializing Hardware...")));
            g_loadingProgress = 15;
            
            // Load cached position from Preferences
            Preferences posPrefs;
            if (posPrefs.begin("position", true)) {
                if (posPrefs.isKey("cached_lat")) {
                    baseUserLat = posPrefs.getDouble("cached_lat", 39.90);
                    baseUserLon = posPrefs.getDouble("cached_lon", 116.40);
                    baseUserAlt = posPrefs.getDouble("cached_alt", 0.0);
                    isManualLocationMode = posPrefs.getBool("use_manual_pos", false);
                    gnssLocationFixed = false; // Loaded from cache, not a live GNSS fix yet!
                    
                    if (abs(baseUserLat) < 0.0001 && abs(baseUserLon) < 0.0001) {
                        baseUserLat = 39.90; // Beijing
                        baseUserLon = 116.40;
                        baseUserAlt = 50.0;
                        LOG_I("APP", "Cached position was zero (0, 0). Fallback to Beijing default coordinates.");
                    }
                    
                    // Sync loaded position to pos_manager
                    PositionData pos = {baseUserLat, baseUserLon, baseUserAlt};
                    if (isManualLocationMode) {
                        pos_manager->setManualPosition(pos);
                        pos_manager->enableManualPosition(true);
                    } else {
                        pos_manager->setPosition(pos);
                        pos_manager->enableManualPosition(false);
                    }
                    
                    LOG_I("APP", "Loaded cached position: lat=%.6f, lon=%.6f, alt=%.1f, useManual=%d", 
                          baseUserLat, baseUserLon, baseUserAlt, isManualLocationMode);
                }
                posPrefs.end();
            }
            
            Language currL_pos = I18N::getLanguage();
            setLoadingStatusText((currL_pos == LANG_ZH) ? "载入观测坐标与太阳模型..." : ((currL_pos == LANG_JA) ? "観測座標・太陽モデルの読み込み中..." : ((currL_pos == LANG_ES) ? "Cargando ubicación y Sol..." : "Loading Location & Sun Data...")));
            g_loadingProgress = 30;
            
            sun_calc = new SunCalculator(pos_manager);
            sun_calc->begin();
            
            // Setup LittleFS for TLE Cache
            TLEUpdater::begin();
            
            // Set default offline time first so getTLE works properly if needed
            current_unix = 0; // We start at 0 so TLEUpdater uses cache regardless of age
            
            // 极速离线 TLE 载入：优先使用 ROM 内置 TLE（纳秒级内存访问，绕过 60+ 次 Flash 磁盘查找与解析）
            Language currL_parse = I18N::getLanguage();
            for (int i = 0; i < NUM_SATELLITES; i++) {
                if ((i & 7) == 0) {
                    vTaskDelay(pdMS_TO_TICKS(1)); // 每 8 颗卫星出让一次调度片喂狗，避免每颗星休眠耗时
                }
                if (g_satellites[i].type == SAT_TYPE_GEO_TV || g_satellites[i].type == SAT_TYPE_DEEP_SPACE) {
                    continue;
                }
                uint32_t norad = g_satellites[i].noradId;
                TLEData builtinTle;
                bool hasBuiltin = TLEManager::getBuiltinTLE(norad, builtinTle);
                
                if (hasBuiltin) {
                    // 内置命中：直接使用 ROM 内置最新固化 TLE（0 毫秒，无磁盘 I/O）
                    builtinTle.baseScore = g_satellites[i].baseScore;
                    lockSatMutex();
                    g_satellites[i].tle = builtinTle;
                    unlockSatMutex();
                } else {
                    // 内置未命中时（如未来扩展的目标）才检查 LittleFS 闪存缓存
                    TLEData loaded_tle;
                    if (TLEUpdater::getTLE(norad, loaded_tle)) {
                        loaded_tle.baseScore = g_satellites[i].baseScore;
                        lockSatMutex();
                        g_satellites[i].tle = loaded_tle;
                        unlockSatMutex();
                    }
                }
                
                // 开机阶段仅加载轻量级 TLE 文本，待 loadSelectedSatellites() 后仅对实际勾选的卫星实例化 SGP4Calc
                g_loadingProgress = 30 + (int)(38.0f * (float)(i + 1) / (float)NUM_SATELLITES);
            }
            
            g_loadingProgress = 70;
            
            // Find the latest TLE Epoch as the initial system time anchor
            uint32_t latestEpoch = TLEManager::getMockTimeAnchor();
            for (int i = 0; i < NUM_SATELLITES; i++) {
                if (g_satellites[i].tle.line1.length() >= 32) {
                    uint32_t ep = parseTleEpoch(g_satellites[i].tle.line1);
                    if (ep > latestEpoch) {
                        latestEpoch = ep;
                    }
                }
            }
            current_unix = latestEpoch;
            g_timeSynced = true;
            LOG_I("APP", "Offline boot: Loaded cached TLEs. System time anchor set to: %u", current_unix);
            
            setLoadingStatusText((currL_parse == LANG_ZH) ? "解算自定义目标与频段数据..." : ((currL_parse == LANG_JA) ? "カスタム目標・周波数の計算中..." : ((currL_parse == LANG_ES) ? "Cargando satélites personalizados..." : "Loading Custom Satellites...")));
            g_loadingProgress = 80;
            
            // Load Custom Satellites from Preferences
            Preferences prefs;
            prefs.begin("satellites", true);
            String customIds = prefs.getString("customIds", "");
            prefs.end();
            
            bool needsSaveCleanup = false;
            if (customIds.length() > 0) {
                int start = 0;
                int end = customIds.indexOf(',');
                while (start < customIds.length()) {
                    String idStr;
                    if (end == -1) {
                        idStr = customIds.substring(start);
                        start = customIds.length();
                    } else {
                        idStr = customIds.substring(start, end);
                        start = end + 1;
                        end = customIds.indexOf(',', start);
                    }
                    
                    int id = idStr.toInt();
                    if (id > 0) {
                        bool isPreset = false;
                        for (int pIdx = 0; pIdx < NUM_BUILTIN_SATELLITES; pIdx++) {
                            if (g_satellites[pIdx].noradId == id) {
                                isPreset = true;
                                break;
                            }
                        }
                        if (isPreset) {
                            needsSaveCleanup = true;
                            continue;
                        }
                        
                        LOG_I("APP", "Loading Custom: %d", id);
                        TLEData loaded_tle;
                        if (TLEUpdater::getTLE(id, loaded_tle)) {
                            SatProfile p;
                            p.noradId = id;
                            p.name = loaded_tle.name;
                            p.color = TFT_WHITE;
                            p.baseScore = 0;
                            p.selected = true;
                            p.iconType = ICON_SATELLITE;
                            p.description = "Custom added satellite.\n\n";
                            p.tle = loaded_tle;
                            p.type = SAT_TYPE_VISUAL;
                            if (p.noradId == 57172 || p.name.indexOf("UMKA") != -1 || p.name.indexOf("RS40S") != -1) {
                                p.downlinkFreq = "437.625";
                                p.radioMode = "SSTV/BPSK";
                                p.type = SAT_TYPE_HAM;
                            } else {
                                String savedFreq = "", savedMode = "";
                                loadSatelliteRadioConfig(p.noradId, savedFreq, savedMode);
                                if (savedFreq.length() > 0) {
                                    p.downlinkFreq = savedFreq;
                                    if (savedMode.length() > 0) p.radioMode = savedMode;
                                    p.type = SAT_TYPE_HAM;
                                }
                            }
                            autoAssignIconAndColor(p.name, p.iconType, p.color);
                            if (NUM_SATELLITES < MAX_SATELLITES) {
                                lockSatMutex();
                                g_satellites[NUM_SATELLITES++] = p;
                                unlockSatMutex();
                            }
                        }
                    }
                }
            }
            
            if (needsSaveCleanup) {
                LOG_I("APP", "Built-in satellites found in custom list. Performing Preferences cleanup.");
                saveCustomSatellites();
            }
            loadSelectedSatellites();
            syncAllSatCalcs();
            updateEncyclopediaFilteredList();
            
            Language currL_boot = I18N::getLanguage();
            setLoadingStatusText((currL_boot == LANG_ZH) ? "构建火箭与群编队数据..." : ((currL_boot == LANG_JA) ? "ロケット・編隊データの構築中..." : ((currL_boot == LANG_ES) ? "Construyendo formaciones..." : "Building Launch Formations...")));
            g_loadingProgress = 90;
            tryLoadRecentLaunchCache();
            
            setLoadingStatusText((currL_boot == LANG_ZH) ? "启动核心推算引擎..." : ((currL_boot == LANG_JA) ? "推算エンジンの起動中..." : ((currL_boot == LANG_ES) ? "Iniciando motor de predicción..." : "Starting Predictor Engine...")));
            g_loadingProgress = 96;

            setLoadingStatusText((currL_boot == LANG_ZH) ? "加载完成，准备就绪！" : ((currL_boot == LANG_JA) ? "ロード完了、準備完了！" : ((currL_boot == LANG_ES) ? "¡Listo!" : "Ready!")));
            g_loadingProgress = 100;
            g_loadingFinished = true;
            vTaskDelete(NULL);
        },
        "SetupLoader",
        6144, // 6KB 栈足以支撑启动加载，避免一次性挤占 10KB 连续大块内存
        NULL,
        2, // Slightly lower than IMU but higher than predictor
        NULL,
        0
    );
    
    // Smooth rendering loop on Core 1 (main setup thread)
    bool needsLangSelect = I18N::isFirstStart();
    int selectedLangIdx = (int)I18N::getLanguage();
    if (selectedLangIdx < 0 || selectedLangIdx > 3) selectedLangIdx = 1; // 默认简体中文

    // 阶段 1：等待后台数据加载完成，且首次开机时完成语言选择
    while (!g_loadingFinished || needsLangSelect) {
        M5Cardputer.update();
        if (needsLangSelect) {
            static bool lastUp = false, lastDown = false, lastEnter = false;
            bool currUp = M5Cardputer.Keyboard.isKeyPressed(';');
            bool currDown = M5Cardputer.Keyboard.isKeyPressed('.');
            bool currEnter = M5Cardputer.Keyboard.isKeyPressed(KEY_ENTER);

            if (currUp && !lastUp) {
                selectedLangIdx = (selectedLangIdx - 1 + 4) % 4;
            }
            if (currDown && !lastDown) {
                selectedLangIdx = (selectedLangIdx + 1) % 4;
            }
            if (currEnter && !lastEnter) {
                I18N::setLanguage((Language)selectedLangIdx);
                I18N::setFirstStartDone();
                needsLangSelect = false;
            }
            lastUp = currUp;
            lastDown = currDown;
            lastEnter = currEnter;
        }
        drawStartupScreen(g_loadingProgress, needsLangSelect, selectedLangIdx);
        updateChainMonoDisplay();
        delay(10);
    }

    // 阶段 2：开机就绪状态，停留在小知识界面，等待用户读完按任意键进入程序
    // 期间绝不进行任何后台计算、联网与搜星操作，保持完全纯净安静，绝无打扰
    Language currL_ready = I18N::getLanguage();
    setLoadingStatusText((currL_ready == LANG_ZH) ? "【 按任意键开始探索 】" : 
                         ((currL_ready == LANG_JA) ? "【 キーを押して開始 】" : 
                         ((currL_ready == LANG_ES) ? "【 Presione tecla para iniciar 】" : "[ Press any key to start ]")));

    // 若刚才进行了语言选择，等待用户释放按键，防止误触立即跳出
    while (M5Cardputer.Keyboard.isPressed()) {
        M5Cardputer.update();
        drawStartupScreen(100, false, 0);
        delay(10);
    }

    while (true) {
        M5Cardputer.update();
        if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
            break; // 用户按下任意键，正式进入主程序！
        }
        drawStartupScreen(100, false, 0);
        updateChainMonoDisplay();
        delay(10);
    }

    // 用户确认进入主系统，正式点火核心推算引擎与后台网络任务
    LOG_I("APP", "[BOOT] User pressed key to exit startup screen. Launching predictor & network tasks...");

    // 1. 启动 Core 0 过境推算引擎任务
    xTaskCreatePinnedToCore(
        predictorTask,
        "PredictorTask",
        8192, // 8KB 任务栈，为多卫星 SGP4/SDP4 轨道积分、地影解算与排序提供稳定安全的栈深度
        NULL,
        1,
        &predictorTaskHandle,
        0
    );

    // 2. 启动 Core 0 后台网络同步任务
    manualWifiToggle = false;
    bool hasPendingRl = hasRecentLaunchPendingReboot();
    if (hasPendingRl) {
        currentSatTab = TAB_RECENT_LAUNCH;
        recentLaunchDownloading = true;
        recentLaunchErrorMsg = (currL_ready == LANG_ZH) ? "重启恢复: 正在更新近期发射..." : "Reboot recovery: updating recent launches...";
        LOG_I("APP", "[BOOT] Pending recent launch update detected. Defaulting to TAB_RECENT_LAUNCH.");
    }
    xTaskCreatePinnedToCore(networkTask, "NetworkTask", 5120, NULL, 1, NULL, 0);
    
    // Draw the final complete state
    drawStartupScreen(100, false, 0);
    
    // Restore decorations for main system view
    if (earth_renderer) {
        earth_renderer->setDrawDecorations(true);
    }
    
    // Calibrate IMU to current orientation on boot (IMU task has stabilized during setup)
    if (attitude) {
        attitude->calibrateHeading();
        LOG_I("APP", "IMU calibrated on boot completed. Center aligned.");
    }
}




void updateEncyclopediaFilteredList() {
    sat_select_view.updateFilteredList();
}

void drawSatSelectPage() {
    sat_select_view.draw(earth_renderer->getCanvas());
}

// 四阶二体开普勒 f&g 级数 + getTEMEFast 混合轨道推进引擎（背景星每 4 帧分片精算，其余帧 0.35us 单精度外推）
static bool propagateSatFast(
    SGP4Calc& calc,
    TemePropState& prop,
    double continuousSimTime,
    float cosGmst,
    float sinGmst,
    bool forceExactSgp4,
    GeodeticCoord& outGeo)
{
    double dt = continuousSimTime - prop.sgp4Time;
    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    bool ok = false;

    if (!forceExactSgp4 && prop.valid && fabs(dt) <= 240.0) {
        float r0Sq = prop.tx * prop.tx + prop.ty * prop.ty + prop.tz * prop.tz;
        if (r0Sq > 4.0e6f) {
            float fdt = (float)dt;
            float invR0 = 1.0f / sqrtf(r0Sq);
            float invR0_2 = invR0 * invR0;
            const float mu = 398600.44f;
            float u = mu * invR0 * invR0_2;
            float rDotV = prop.tx * prop.vx + prop.ty * prop.vy + prop.tz * prop.vz;
            float v0Sq = prop.vx * prop.vx + prop.vy * prop.vy + prop.vz * prop.vz;
            float p = rDotV * invR0_2;
            float q = v0Sq * invR0_2 - u;

            float dt2 = fdt * fdt;
            float dt3 = dt2 * fdt;
            float dt4 = dt2 * dt2;
            float k4 = u * (3.0f * q - 15.0f * p * p + u);

            float f = 1.0f - 0.5f * u * dt2 + 0.5f * u * p * dt3 + (1.0f / 24.0f) * k4 * dt4;
            float g = fdt - (1.0f / 6.0f) * u * dt3 + 0.25f * u * p * dt4;
            float fdot = -u * fdt + 1.5f * u * p * dt2 + (1.0f / 6.0f) * k4 * dt3;
            float gdot = 1.0f - 0.5f * u * dt2 + u * p * dt3;

            rx = f * prop.tx + g * prop.vx;
            ry = f * prop.ty + g * prop.vy;
            rz = f * prop.tz + g * prop.vz;
            vx = fdot * prop.tx + gdot * prop.vx;
            vy = fdot * prop.ty + gdot * prop.vy;
            vz = fdot * prop.tz + gdot * prop.vz;
            ok = true;
        }
    }

    if (!ok) {
        double dtx, dty, dtz, dvx, dvy, dvz;
        if (!calc.getTEMEFast(continuousSimTime, dtx, dty, dtz, dvx, dvy, dvz)) {
            prop.valid = false;
            return false;
        }
        if (std::isnan(dtx) || std::isnan(dty) || std::isnan(dtz) ||
            std::isinf(dtx) || std::isinf(dty) || std::isinf(dtz)) {
            prop.valid = false;
            return false;
        }
        rx = (float)dtx; ry = (float)dty; rz = (float)dtz;
        vx = (float)dvx; vy = (float)dvy; vz = (float)dvz;
        prop.tx = rx; prop.ty = ry; prop.tz = rz;
        prop.vx = vx; prop.vy = vy; prop.vz = vz;
        prop.sgp4Time = continuousSimTime;
        prop.valid = true;
    }

    float ex = rx * cosGmst + ry * sinGmst;
    float ey = -rx * sinGmst + ry * cosGmst;
    float ez = rz;
    const float omegaE = 7.2921159e-5f;
    prop.ecefX = ex;
    prop.ecefY = ey;
    prop.ecefZ = ez;
    prop.ecefVx = (vx * cosGmst + vy * sinGmst) + omegaE * ey;
    prop.ecefVy = (-vx * sinGmst + vy * cosGmst) - omegaE * ex;
    prop.ecefVz = vz;

    float latDeg, lonDeg, altKm;
    CoordTransform::ecefToGeodeticFast(ex, ey, ez, latDeg, lonDeg, altKm);
    outGeo.lat = (double)latDeg;
    outGeo.lon = (double)lonDeg;
    outGeo.alt = (double)altKm;
    return true;
}

// 快速解算所有已选卫星在当前连续模拟时间的 SGP4 实时地心/大地坐标 (专用于射频巡天与浑仪舵机追焦)
void updateSelectedSatRealtimePositions(double continuousSimTime, double current_gmst) {
    struct FastSnap {
        int idx;
        std::shared_ptr<SGP4Calc> calc;
        SatelliteType type;
        uint32_t noradId;
        double geoSlotLon;
    };
    FastSnap snaps[MAX_TOTAL_SELECTED_SATS + 8];
    int snapCount = 0;

    lockSatMutex();
    for (int i = 0; i < NUM_SATELLITES; i++) {
        if (!g_satellites[i].selected) {
            g_satCaches[i].lastGeoValid = false;
            g_satCaches[i].isVisible = false;
            continue;
        }
        if (snapCount < (int)(sizeof(snaps) / sizeof(snaps[0]))) {
            FastSnap& s = snaps[snapCount++];
            s.idx = i;
            s.calc = g_satellites[i].calc;
            s.type = g_satellites[i].type;
            s.noradId = g_satellites[i].noradId;
            s.geoSlotLon = (s.type == SAT_TYPE_GEO_TV) ? getGeoSlotLongitude(s.noradId, g_satellites[i].uplinkFreq) : 0.0;
        }
    }
    unlockSatMutex();

    static uint8_t s_rfShard = 0;
    s_rfShard++;
    float cosGmst = cosf((float)current_gmst);
    float sinGmst = sinf((float)current_gmst);

    for (int k = 0; k < snapCount; k++) {
        const FastSnap& s = snaps[k];
        int i = s.idx;
        if (s.type == SAT_TYPE_GEO_TV) {
            GeodeticCoord geo;
            ECEFCoord ecef;
            TopocentricCoord topo;
            double skew = 0.0;
            calculateGeoSatPosition(s.geoSlotLon, baseUserLat, baseUserLon, baseUserAlt, geo, ecef, topo, skew);
            g_satCaches[i].lastGeo = geo;
            g_satCaches[i].lastGeoValid = true;
        } else if (s.calc) {
            bool forceExact = ((k & 3) == (s_rfShard & 3));
            GeodeticCoord geo;
            if (propagateSatFast(*s.calc, g_satCaches[i].prop, continuousSimTime, cosGmst, sinGmst, forceExact, geo)) {
                g_satCaches[i].lastGeo = geo;
                g_satCaches[i].lastGeoValid = true;
            } else {
                g_satCaches[i].lastGeoValid = false;
            }
        } else {
            g_satCaches[i].lastGeoValid = false;
        }
    }
}

void updateRadioTrackingPipeline(uint32_t currentSimTime, int32_t tmOffset) {
    if (appState != STATE_MAIN && !RfConsoleView::getInstance().isActive()) {
        return;
    }
    // 当在主界面且用户正在长按时间调整键滚动时光机时，跳过后台射频管线调度，确保 3D 地球与卫星运动极致丝滑
    if (!RfConsoleView::getInstance().isActive() && lastTimeAdjustMillis != 0) {
        return;
    }
    RadioTrackingPipeline::update(currentSimTime, tmOffset);
}

void loop() {
    SpaceAudio::update();
    if (HardwareConfig::getInstance().isEnabled(HW_MOD_UNIT_8SERVOS)) {
        gimbal.tick();
    }
    // 时间机器松手 250ms 后敏捷恢复后台巡天与跨天过境检测
    if (lastTimeAdjustMillis != 0 && millis() - lastTimeAdjustMillis > 250) {
        lastTimeAdjustMillis = 0;
        if (predictorTaskHandle != NULL) {
            // Suspended check removed in cooperative mode
            
            // Only perform day-crossing prediction checks if the recommended passes panel is actually open
            if (showRecommendations) {
                // Check if timezone adjusted day boundary is crossed
                uint32_t targetTime = current_unix + timeMachineOffset;
                bool isCacheValid = false;
                lockPassMutex();
                uint32_t baseTime = 0;
                if (predictionsReady && lastPredictionBaseTime != 0) {
                    baseTime = lastPredictionBaseTime;
                } else if (g_orbitCalculating && g_currentPredictingBaseTime != 0) {
                    baseTime = g_currentPredictingBaseTime;
                }
                
                if (baseTime != 0) {
                    int tzOffsetSec = pos_manager ? pos_manager->getTimezoneManager()->getTimezoneOffset(baseUserLat, baseUserLon) : ((int)round(baseUserLon / 15.0) * 3600);
                    uint32_t day1 = (baseTime + tzOffsetSec) / 86400;
                    uint32_t day2 = (targetTime + tzOffsetSec) / 86400;
                    if (day1 == day2 && getTonightEndUnix(baseTime) == getTonightEndUnix(targetTime)) {
                        isCacheValid = true;
                    }
                }
                unlockPassMutex();
                
                if (!isCacheValid) {
                    // Serial.printf("[Debug] Time Machine resumed but cache invalid (day crossed). Resetting prediction. baseTime=%u, targetTime=%u\n", baseTime, targetTime);
                    lockPassMutex();
                    predictionsReady = false;
                    lastPredictionBaseTime = 0; // Invalid cache
                    g_currentPredictingBaseTime = 0;
                    cancelPrediction = true; // 跨天时必须打断当前进行的计算并重算
                    unlockPassMutex();
                    triggerPrediction = true;
                } else {
                    // Serial.printf("[Debug] Time Machine resumed, cache is valid (same day). Continuing calculation or keeping cache. baseTime=%u\n", baseTime);
                }
            } else {
                // Serial.println("[Debug] Time Machine resumed. Panel closed, skipping cross-day recalculation checks.");
            }
        }
    }

    // Debug helper to clear update timestamp via serial
    if (Serial.available()) {
        char debugChar = Serial.read();
        if (debugChar == 'c' || debugChar == 'C') {
            if (LittleFS.exists("/recent_last_update.txt")) {
                LittleFS.remove("/recent_last_update.txt");
                LOG_I("APP", "Local update timestamp cleared! Rate limit bypassed.");
            } else {
                LOG_I("APP", "No timestamp file found. Ready to download.");
            }
        }
    }

    // Sync coordinates and manual mode from pos_manager to main.cpp global variables
    if (pos_manager) {
        PositionData currentPos = pos_manager->getPosition();
        double oldLat = baseUserLat;
        double oldLon = baseUserLon;
        double oldAlt = baseUserAlt;
        
        baseUserLat = currentPos.latitude;
        baseUserLon = currentPos.longitude;
        baseUserAlt = currentPos.altitude;
        isManualLocationMode = pos_manager->isManualPositionEnabled();
        
        if (abs(baseUserLat - oldLat) > 0.01 || abs(baseUserLon - oldLon) > 0.01 || abs(baseUserAlt - oldAlt) > 100.0) {
            // Serial.printf("[Debug] Cache reset due to main loop coords change: oldLat=%f, newLat=%f, oldLon=%f, newLon=%f, oldAlt=%f, newAlt=%f\n", 
            //               oldLat, baseUserLat, oldLon, baseUserLon, oldAlt, baseUserAlt);
            lockPassMutex();
            lastPredictionBaseTime = 0; // 缓存失效
            predictionsReady = false;
            unlockPassMutex();
            if (showRecommendations) {
                triggerPrediction = true;
            }
        }
    }

    if (g_recentLaunchRefreshPending && !g_networkActive) {
        g_recentLaunchRefreshPending = false;
        recentLaunchDownloading = false; // Reset downloading flag early to unlock file reads for loading
        
        std::vector<RecentLaunchItem> tempLaunches;
        std::vector<std::vector<float>> rawPhases;
        if (OrbitDataProvider::loadRecentLaunchesFromCache(tempLaunches, &rawPhases) && !tempLaunches.empty()) {
            calculateFormationsForItems(tempLaunches, &rawPhases);
            
            std::sort(tempLaunches.begin(), tempLaunches.end(), [](const RecentLaunchItem& a, const RecentLaunchItem& b) {
                auto getTrueYearAndNum = [](const String& id) -> std::pair<int, int> {
                    if (id.length() < 5) return {0, 0};
                    int yr = id.substring(0, 2).toInt();
                    int trueYr = (yr >= 50) ? (1900 + yr) : (2000 + yr);
                    int num = id.substring(2).toInt();
                    return {trueYr, num};
                };
                auto valA = getTrueYearAndNum(a.batchId);
                auto valB = getTrueYearAndNum(b.batchId);
                if (valA.first != valB.first) {
                    return valA.first > valB.first;
                }
                return valA.second > valB.second;
            });
            
            // 恢复更新前用户已勾选的发射批次状态
            if (!g_savedRecentLaunchSelBatchIds.empty()) {
                for (auto& item : tempLaunches) {
                    for (const auto& selId : g_savedRecentLaunchSelBatchIds) {
                        if (item.batchId == selId) {
                            item.selected = true;
                            break;
                        }
                    }
                }
                g_savedRecentLaunchSelBatchIds.clear();
                g_savedRecentLaunchSelBatchIds.shrink_to_fit();
            }

            // 后台下载后同步写入最新快照，供下次开机毫秒级启动
            OrbitDataProvider::saveRecentLaunchesMeta(tempLaunches);
            
            lockSatMutex();
            g_recentLaunches = std::move(tempLaunches);
            
            bool hasSelected = false;
            for (auto& item : g_recentLaunches) {
                if (item.selected) {
                    if (item.batchId == recentLaunchActiveBatchId) {
                        hasSelected = true;
                    }
                    initRecentLaunchCalcs(item);
                }
            }
            if (!hasSelected && g_recentLaunchFocusMode) {
                for (auto& item : g_recentLaunches) {
                    if (item.selected) {
                        recentLaunchActiveBatchId = item.batchId;
                        initRecentLaunchCalcs(item);
                        hasSelected = true;
                        break;
                    }
                }
                if (!hasSelected) {
                    g_recentLaunchFocusMode = false;
                    recentLaunchActiveBatchId = "";
                    g_repSatInitialized = false;
                }
            }
            unlockSatMutex();
            recentLaunchSelectedIndex = 0;
            recentLaunchDownloadSuccess = true;
            if (recentLaunchBypassed) {
                recentLaunchErrorMsg = I18N::get(TXT_RL_CACHED_LIMIT);
            } else {
                recentLaunchErrorMsg = I18N::get(TXT_UPDATE_SUCCESS_CACHE);
            }
            LOG_I("APP", "Applied new recent launches safely on main core.");
        } else {
            recentLaunchErrorMsg = I18N::get(TXT_PARSE_CACHE_FAILED);
        }
        recentLaunchDownloadFinishedMs = millis();
    }

    static unsigned long s_lastAnimLoopMs = 0;
    M5Cardputer.update();

    // ---------------------------------------------------------
    // 主动息屏与低功耗待机状态机 (BtnG0 Active Screen-Off Pipeline)
    // ---------------------------------------------------------
    if (g_screenPowerState == SCREEN_STATE_OFF) {
        // 息屏待机状态：检测键盘任意键或侧边按键唤醒
        bool hasWakeup = M5Cardputer.BtnA.wasPressed() || 
                         M5Cardputer.Keyboard.isPressed() || 
                         M5Cardputer.Keyboard.isChange();
        if (hasWakeup) {
            setCpuFrequencyMhz(240); // 瞬间恢复 240MHz 满血算力
            M5Cardputer.Display.wakeup();
            M5Cardputer.Display.setBrightness(currentBrightness);
            if (imu) imu->enable();
            g_isScreenOff = false;
            g_screenPowerState = SCREEN_STATE_ON;
            s_lastAnimLoopMs = millis();
            last_update = millis();
            return; // 消费本次唤醒键
        }

        // 息屏期间后台时钟单调推进
        time_t sysTimeNow = time(nullptr);
        if (sysTimeNow >= 1704067200) {
            current_unix = (uint32_t)sysTimeNow;
        } else {
            static unsigned long last_off_tick = millis();
            unsigned long now_ms = millis();
            if (now_ms - last_off_tick >= 1000) {
                unsigned long el = (now_ms - last_off_tick) / 1000;
                current_unix += el;
                last_off_tick += el * 1000;
            }
        }

        // RF 控制台界面特例保持：若处于 RfConsoleView 且安装了 Cap LoRa-1262，持续保持多普勒调谐与射频接收落盘
        if (RfConsoleView::getInstance().isActive() && HardwareConfig::getInstance().isEnabled(HW_MOD_CAP_LORA1262)) {
            updateRadioTrackingPipeline(current_unix + timeMachineOffset, timeMachineOffset);
            if (HardwareConfig::getInstance().isEnabled(HW_MOD_UNIT_8SERVOS) && gimbal.isOnline()) {
                gimbal.tick();
                GimbalTrackingPipeline::update(current_unix + timeMachineOffset);
            }
        }

        // 息屏低功耗让出 CPU 核心
        vTaskDelay(pdMS_TO_TICKS(20));
        return;
    }

    if (g_screenPowerState == SCREEN_STATE_COUNTDOWN) {
        // 倒计时状态：用户再次按 BtnA 或键盘任意键立即取消倒计时
        bool cancelCountdown = M5Cardputer.BtnA.wasPressed() || 
                               M5Cardputer.Keyboard.isPressed() || 
                               M5Cardputer.Keyboard.isChange();
        if (cancelCountdown) {
            g_screenPowerState = SCREEN_STATE_ON;
            return; // 消费取消按键，避免误触界面操作
        }

        // 倒计时超时判定（3秒）
        if (millis() - g_screenCountdownStartMs >= SCREEN_COUNTDOWN_DURATION_MS) {
            g_screenPowerState = SCREEN_STATE_OFF;
            g_isScreenOff = true;
            M5Cardputer.Display.setBrightness(0);
            M5Cardputer.Display.sleep();
            ChainMonoView::clearDisplay();
            if (imu) imu->disable();
            if (!RfConsoleView::getInstance().isActive() || !HardwareConfig::getInstance().isEnabled(HW_MOD_CAP_LORA1262)) {
                HalRadio::getInstance().sleep();
            }
            setCpuFrequencyMhz(80); // 息屏后动态降频至 80MHz，功耗立降 25~30mA（APB 80MHz 保持 SPI/UART 时序精确，后台收星收信零损耗）
            return;
        }
    } else {
        // 正常运行状态：按下侧边 BtnG0 触发 3 秒倒计时
        if (M5Cardputer.BtnA.wasPressed()) {
            g_screenPowerState = SCREEN_STATE_COUNTDOWN;
            g_screenCountdownStartMs = millis();
        }
    }

    // 推进物理弹簧动效引擎
    unsigned long animNowMs = millis();
    if (s_lastAnimLoopMs == 0) s_lastAnimLoopMs = animNowMs;
    float animDt = (animNowMs - s_lastAnimLoopMs) / 1000.0f;
    s_lastAnimLoopMs = animNowMs;
    SpringScheduler::update(animDt);

    bool isFastForwarding = (lastTimeAdjustMillis != 0) || showRecommendations;
    g_isFastForwarding = isFastForwarding;

    // 1. 全局系统时间推进引擎（所有界面与模式下统一单调前进）
    time_t sysTimeNow = time(nullptr);
    if (sysTimeNow >= 1704067200) { // 2024-01-01 后有效时间（已通过 NTP 或 GPS 授时）
        current_unix = (uint32_t)sysTimeNow;
    } else {
        // 未授时的离线推演基准时间推进：按真实流逝时间单调累加，杜绝跳帧与漏秒
        static unsigned long last_unix_tick = millis();
        unsigned long now_ms = millis();
        if (now_ms - last_unix_tick >= 1000) {
            unsigned long elapsed_sec = (now_ms - last_unix_tick) / 1000;
            current_unix += elapsed_sec;
            last_unix_tick += elapsed_sec * 1000;
        }
    }

    // 1.5 锁相追踪每次 current_unix 秒跳变的精确毫秒起点，确保亚秒级连续模拟时间严格单调递增，消除每秒回跳抽搐
    static uint32_t s_lastObservedUnix = 0;
    static unsigned long s_unixSecondStartMs = 0;
    if (current_unix != s_lastObservedUnix) {
        s_lastObservedUnix = current_unix;
        s_unixSecondStartMs = millis();
    }
    double g_subsecondFraction = (double)min(999UL, millis() - s_unixSecondStartMs) / 1000.0;

    // 2. GNSS 状态处理与授时同步引擎（全局执行，不受任何界面 return 阻断）
    if (gnss && (lastTimeAdjustMillis == 0)) {
        gnss->update();

        if (gnssStartTime == 0) gnssStartTime = millis();
        if (gnss->isModuleInitialized() && !gnss->isInStandbyMode()) {
            if (gnss->getStatus() == GNSS_STATUS_LOCKED) {
                GnssData gData = gnss->getData();
                if (gData.isValid && (abs(gData.latitude) > 0.0001 || abs(gData.longitude) > 0.0001)) {
                    double oldLat = baseUserLat;
                    double oldLon = baseUserLon;
                    double oldAlt = baseUserAlt;
                    baseUserLat = gData.latitude;
                    baseUserLon = gData.longitude;
                    baseUserAlt = gData.altitude;
                    gnssLocationFixed = true;
                    
                    if (pos_manager) {
                        PositionData pos = {baseUserLat, baseUserLon, baseUserAlt};
                        pos_manager->setPosition(pos);
                    }
                    
                    if (abs(baseUserLat - oldLat) > 0.01 || abs(baseUserLon - oldLon) > 0.01 || abs(baseUserAlt - oldAlt) > 100.0) {
                        lockPassMutex();
                        lastPredictionBaseTime = 0; // 缓存失效
                        predictionsReady = false;
                        unlockPassMutex();
                    }
                    
                    static unsigned long lastGnssNvsSaveMs = 0;
                    static double lastSavedLat = 999.0;
                    static double lastSavedLon = 999.0;
                    bool posChangedForSave = (abs(baseUserLat - lastSavedLat) > 0.01 || abs(baseUserLon - lastSavedLon) > 0.01);
                    if (posChangedForSave && (lastGnssNvsSaveMs == 0 || millis() - lastGnssNvsSaveMs > 60000)) {
                        lastGnssNvsSaveMs = millis();
                        lastSavedLat = baseUserLat;
                        lastSavedLon = baseUserLon;
                        Preferences posPrefs;
                        if (posPrefs.begin("position", false)) {
                            posPrefs.putDouble("cached_lat", baseUserLat);
                            posPrefs.putDouble("cached_lon", baseUserLon);
                            posPrefs.putDouble("cached_alt", baseUserAlt);
                            posPrefs.putBool("use_manual_pos", false);
                            posPrefs.end();
                        }
                    }
                }
                
                static bool gnssTimeSynced = false;
                if (gData.timeValid && gData.dateValid && !gnssTimeSynced) {
                    uint32_t gpsUnix = convertGNSSDateToUnix(gData.year, gData.month, gData.day, gData.hour, gData.minute, gData.second);
                    current_unix = gpsUnix;
                    
                    // 核心关键：同步设置 ESP32 硬件 RTC 系统时钟，使硬件定时器连续精准计时
                    struct timeval tv;
                    tv.tv_sec = gpsUnix;
                    tv.tv_usec = 0;
                    settimeofday(&tv, nullptr);
                    
                    gnssTimeSynced = true;
                    g_timeSynced = true;
                    LOG_I("APP", "Time synced to GNSS UTC: %u (Hardware RTC synchronized)", current_unix);
                    
                    // 重新触发卫星过境推演
                    lockPassMutex();
                    predictionsReady = false;
                    lastPredictionBaseTime = 0; // 缓存失效
                    unlockPassMutex();
                    triggerPrediction = true;
                }
                
                gnssTimedOut = false;
                LOG_I("APP", "GNSS Locked. Location/Time synced. Entering standby mode to save power.");
                gnss->enterStandbyMode();
            } else {
                unsigned long timeoutDuration = gnssManualMode ? 600000 : 300000;
                if (millis() - gnssStartTime > timeoutDuration) {
                    LOG_I("APP", "GNSS Timeout. Entering standby mode to save power.");
                    gnssTimedOut = true;
                    gnss->enterStandbyMode();
                }
            }
        }
    }

    // 主地球仪视图解锁 ~60 FPS (16ms)，二级菜单保持 30 FPS (33ms) 兼顾响应与功耗
    const unsigned long targetFrameIntervalMs = (appState == STATE_MAIN && !showRecommendations && !showHelp && !RfConsoleView::getInstance().isActive()) ? 16UL : 33UL;
    unsigned long nowRenderMs = millis();
    if (nowRenderMs - last_update < targetFrameIntervalMs) {
        if (targetFrameIntervalMs - (nowRenderMs - last_update) > 2UL) {
            delay(1); // 抑制空闲空转时数千 Hz 的键盘总线高频扫描噪音
        }
        return;
    }
    if (true) {
        float renderFrameDt = (last_update == 0) ? 0.016f : ((nowRenderMs - last_update) / 1000.0f);
        if (renderFrameDt < 0.005f) renderFrameDt = 0.005f;
        if (renderFrameDt > 0.100f) renderFrameDt = 0.100f;
        last_update = nowRenderMs;
        
        // Action keys state from last frame (for edge detection / single-press action)
        static bool lastSemi = false;
        static bool lastDot = false;
        static bool lastComma = false;
        static bool lastSlash = false;
        static bool lastO = false;
        static bool lastV = false;
        static bool lastEnter = false;
        static bool lastBack = false;
        static bool lastEsc = false;
        static bool lastTick = false;
        static bool lastBracketL = false;
        static bool lastBracketR = false;
        static bool lastC = false;
        static bool lastR = false;
        static bool lastW = false;
        static bool lastS = false;
        static bool lastH = false;
        static bool lastG = false;
        static bool lastY = false;
        static bool lastN = false;
        static bool lastD = false;
        static bool lastF = false;
        static bool lastA = false;
        static bool lastTab = false;
        static bool lastShift = false;
        static bool lastL = false;
        static bool lastSpace = false;
        static bool lastM = false;
        static bool lastCtrl = false;
        static bool lastT = false;
        static bool lastP = false;
        static bool lastB = false;

        bool currSemi = M5Cardputer.Keyboard.isKeyPressed(';');
        bool currDot = M5Cardputer.Keyboard.isKeyPressed('.');
        bool currComma = M5Cardputer.Keyboard.isKeyPressed(',');
        bool currSlash = M5Cardputer.Keyboard.isKeyPressed('/');
        bool currO = M5Cardputer.Keyboard.isKeyPressed('o') || M5Cardputer.Keyboard.isKeyPressed('O');
        bool currV = M5Cardputer.Keyboard.isKeyPressed('v') || M5Cardputer.Keyboard.isKeyPressed('V');
        bool currEnter = M5Cardputer.Keyboard.isKeyPressed(KEY_ENTER);
        bool currBack = M5Cardputer.Keyboard.isKeyPressed(KEY_BACKSPACE);
        bool currEsc = M5Cardputer.Keyboard.isKeyPressed(27);  // ESC
        bool currTick = M5Cardputer.Keyboard.isKeyPressed('`');
        bool currBracketL = M5Cardputer.Keyboard.isKeyPressed('[');
        bool currBracketR = M5Cardputer.Keyboard.isKeyPressed(']');
        bool currC = M5Cardputer.Keyboard.isKeyPressed('c') || M5Cardputer.Keyboard.isKeyPressed('C');
        bool currR = M5Cardputer.Keyboard.isKeyPressed('r') || M5Cardputer.Keyboard.isKeyPressed('R');
        bool currW = M5Cardputer.Keyboard.isKeyPressed('w') || M5Cardputer.Keyboard.isKeyPressed('W');
        bool currS = M5Cardputer.Keyboard.isKeyPressed('s') || M5Cardputer.Keyboard.isKeyPressed('S');
        bool currH = M5Cardputer.Keyboard.isKeyPressed('h') || M5Cardputer.Keyboard.isKeyPressed('H');
        bool currG = M5Cardputer.Keyboard.isKeyPressed('g') || M5Cardputer.Keyboard.isKeyPressed('G');
        bool currY = M5Cardputer.Keyboard.isKeyPressed('y') || M5Cardputer.Keyboard.isKeyPressed('Y');
        bool currN = M5Cardputer.Keyboard.isKeyPressed('n') || M5Cardputer.Keyboard.isKeyPressed('N');
        bool currD = M5Cardputer.Keyboard.isKeyPressed('d') || M5Cardputer.Keyboard.isKeyPressed('D');
        bool currF = M5Cardputer.Keyboard.isKeyPressed('f') || M5Cardputer.Keyboard.isKeyPressed('F');
        bool currA = M5Cardputer.Keyboard.isKeyPressed('a') || M5Cardputer.Keyboard.isKeyPressed('A');
        bool currTab = M5Cardputer.Keyboard.isKeyPressed(KEY_TAB);
        bool currShift = M5Cardputer.Keyboard.isKeyPressed(KEY_LEFT_SHIFT) || M5Cardputer.Keyboard.keysState().shift;
        bool currL = M5Cardputer.Keyboard.isKeyPressed('l') || M5Cardputer.Keyboard.isKeyPressed('L');
        bool currSpace = M5Cardputer.Keyboard.isKeyPressed(' ');
        bool currM = M5Cardputer.Keyboard.isKeyPressed('m') || M5Cardputer.Keyboard.isKeyPressed('M');
        bool currCtrl = M5Cardputer.Keyboard.isKeyPressed(KEY_LEFT_CTRL) || M5Cardputer.Keyboard.keysState().ctrl;
        bool currT = M5Cardputer.Keyboard.isKeyPressed('t') || M5Cardputer.Keyboard.isKeyPressed('T');
        bool currP = M5Cardputer.Keyboard.isKeyPressed('p') || M5Cardputer.Keyboard.isKeyPressed('P');
        bool currB = M5Cardputer.Keyboard.isKeyPressed('b') || M5Cardputer.Keyboard.isKeyPressed('B');

        static bool s_bootKeyFlushed = false;
        if (!s_bootKeyFlushed) {
            lastSemi = currSemi; lastDot = currDot; lastComma = currComma; lastSlash = currSlash;
            lastO = currO; lastV = currV; lastEnter = currEnter; lastBack = currBack;
            lastEsc = currEsc; lastTick = currTick; lastBracketL = currBracketL; lastBracketR = currBracketR;
            lastC = currC; lastR = currR; lastW = currW; lastS = currS;
            lastH = currH; lastG = currG; lastY = currY; lastN = currN;
            lastD = currD; lastF = currF; lastA = currA; lastTab = currTab; lastShift = currShift; lastL = currL;
            lastSpace = currSpace; lastM = currM; lastCtrl = currCtrl; lastP = currP; lastB = currB;
            s_bootKeyFlushed = true;
            currSemi = currDot = currComma = currSlash = currO = currV = false;
            currEnter = currBack = currEsc = currTick = currBracketL = currBracketR = false;
            currC = currR = currW = currS = currH = currG = currY = currN = currD = currF = currA = false;
            currTab = currShift = currL = currSpace = currM = currCtrl = currP = currB = false;
        }

        bool justSemi = currSemi && !lastSemi;
        bool justDot = currDot && !lastDot;
        bool justComma = currComma && !lastComma;
        bool justSlash = currSlash && !lastSlash;
        bool justO = currO && !lastO;
        bool justV = currV && !lastV;
        bool justEnter = currEnter && !lastEnter;
        bool justBack = currBack && !lastBack;
        bool justEsc = currEsc && !lastEsc;
        bool justTick = currTick && !lastTick;
        bool justBracketL = currBracketL && !lastBracketL;
        bool justBracketR = currBracketR && !lastBracketR;
        bool justC = currC && !lastC;
        
        // R 键支持短按与长按解耦：持续按住 700ms 触发长按跳跃至 12月24日 20:00 (圣诞快速测试通道)
        static unsigned long s_rPressStartTime = 0;
        static bool s_rLongPressHandled = false;
        bool justR = false;
        bool justLongR = false;

        bool allowLongPressR = (appState == STATE_MAIN);
        if (!allowLongPressR) {
            justR = currR && !lastR;
            s_rPressStartTime = 0;
            s_rLongPressHandled = false;
        } else {
            if (currR && !lastR) {
                s_rPressStartTime = millis();
                s_rLongPressHandled = false;
            } else if (currR && !s_rLongPressHandled) {
                if (s_rPressStartTime > 0 && (millis() - s_rPressStartTime >= 700)) {
                    s_rLongPressHandled = true;
                    justLongR = true;
                }
            }

            if (!currR && lastR) {
                if (!s_rLongPressHandled) {
                    justR = true;
                }
                s_rPressStartTime = 0;
                s_rLongPressHandled = false;
            }
        }
        
        // W 键支持短按与长按解耦：持续按住 800ms 触发长按开启 WiFi 并强制扫描
        static unsigned long s_wPressStartTime = 0;
        static bool s_wLongPressHandled = false;
        bool justW = false;
        bool justLongW = false;

        bool allowLongPressW = (appState != STATE_WIFI_SETUP)
                               && !g_showCategoryFilterDialog;

        if (!allowLongPressW) {
            justW = currW && !lastW;
            s_wPressStartTime = 0;
            s_wLongPressHandled = false;
        } else {
            if (currW && !lastW) {
                s_wPressStartTime = millis();
                s_wLongPressHandled = false;
            } else if (currW && !s_wLongPressHandled) {
                if (s_wPressStartTime > 0 && (millis() - s_wPressStartTime >= 800)) {
                    s_wLongPressHandled = true;
                    justLongW = true;
                }
            }

            if (!currW && lastW) {
                if (!s_wLongPressHandled) {
                    justW = true;
                }
                s_wPressStartTime = 0;
                s_wLongPressHandled = false;
            }
        }

        bool justS = currS && !lastS;
        bool justH = currH && !lastH;
        bool justG = currG && !lastG;
        bool justY = currY && !lastY;
        bool justN = currN && !lastN;
        bool justD = currD && !lastD;
        bool justF = currF && !lastF;
        bool justA = currA && !lastA;
        bool justTab = currTab && !lastTab;
        bool justShift = currShift && !lastShift;
        bool justL = currL && !lastL;
        bool justSpace = currSpace && !lastSpace;
        bool justM = currM && !lastM;
        bool justCtrl = currCtrl && !lastCtrl;
        bool justT = currT && !lastT;
        bool justP = currP && !lastP;
        bool justB = currB && !lastB;
        // 加减键 (=/+ 与 -/_) 独立边沿检测：不能依赖 Keyboard.isChange()，
        // 因为该函数会消费变化标志，离散按键入口处已调用过一次，后续再调用恒为 false
        static bool s_lastPlusKey = false;
        static bool s_lastMinusKey = false;
        bool currPlusKey = M5Cardputer.Keyboard.isKeyPressed('=') || M5Cardputer.Keyboard.isKeyPressed('+');
        bool currMinusKey = M5Cardputer.Keyboard.isKeyPressed('-') || M5Cardputer.Keyboard.isKeyPressed('_');
        bool justPlus = currPlusKey && !s_lastPlusKey;
        bool justMinus = currMinusKey && !s_lastMinusKey;
        s_lastPlusKey = currPlusKey;
        s_lastMinusKey = currMinusKey;
        bool hasAnyKeyJustPressed = justSemi || justDot || justComma || justSlash || justO || justV || justEnter || justBack || justEsc || justTick || justBracketL || justBracketR || justC || justR || justLongR || justW || justLongW || justS || justH || justG || justY || justN || justD || justF || justA || justTab || justShift || justL || justSpace || justM || justCtrl || justT || justP || justB;

        // 礼物投递横幅：用户按任意键后消失
        if (hasAnyKeyJustPressed && SantaTracker::isDeliveryBannerActive()) {
            SantaTracker::dismissDeliveryBanner();
        }

        // RF Console 全屏终端模式 (仅在主界面下按 Ctrl 开启，退出统一按 Esc 键)
        if (justCtrl && appState == STATE_MAIN && !RfConsoleView::getInstance().isActive()) {
            RfConsoleView::getInstance().setActive(true);
        }

        if (RfConsoleView::getInstance().isActive()) {
            if (justTab) {
                int modCount = SantaTracker::isDecember() ? 3 : 2;
                int nextMode = (earth_renderer->getVisualMode() + 1) % modCount;
                earth_renderer->setVisualMode(nextMode);
            }
            bool justZero = (M5Cardputer.Keyboard.keysState().word.size() > 0 && M5Cardputer.Keyboard.keysState().word[0] == '0');
            RfConsoleView::getInstance().handleKeys(justSemi, justDot, justEnter, justD, (justEsc || justTick), justT, justComma, justSlash, (justZero || justR), justY, justN, timeMachineOffset, justBracketL, justBracketR, justB);
            if (!RfConsoleView::getInstance().isActive()) {
                // 用户按 Esc 退出了 RF 控制台，立即复位 Canvas 全局状态，防止污染主界面文字排版
                auto c = earth_renderer->getCanvas();
                if (c) {
                    c->setTextDatum(top_left);
                    c->clearClipRect();
                }
            } else {
                // 1. 同步时光机平滑弹簧
                g_smoothTimeMachineOffset.set((float)timeMachineOffset);

                // 2. 亚秒级连续模拟时间与 GMST 解算 (确保 RF 控制台、天球雷达与浑仪舵机时间基准严格一致)
                double subsecondFraction = g_subsecondFraction;
                double continuousSimTime = (double)current_unix + subsecondFraction + (double)timeMachineOffset;
                double current_gmst = CoordTransform::getGMST(CoordTransform::unixToJulian(continuousSimTime));
                uint32_t currentSimTime = (uint32_t)((int64_t)current_unix + (int64_t)timeMachineOffset);

                // 3. 更新已选卫星空间位置，确保射频雷达与舵机云台解算均基于最新空间坐标
                updateSelectedSatRealtimePositions(continuousSimTime, current_gmst);

                // 4. 实时解算当前无线电跟踪状态与多普勒频移，支持时光机快进/倒退
                updateRadioTrackingPipeline(currentSimTime, timeMachineOffset);

                // 5. 驱动 3 轴浑仪舵机云台实时追焦过境卫星 (与主地球仪界面保持一致的自主巡天)
                if (HardwareConfig::getInstance().isEnabled(HW_MOD_UNIT_8SERVOS) && gimbal.isOnline() && appState != STATE_SERVO_TEST) {
                    GimbalTrackingPipeline::update(currentSimTime);
                }

                auto c = earth_renderer->getCanvas();
                if (c) {
                    RfConsoleView::getInstance().draw(c, 240, 135);
                    pushCanvasWithFilter();
                }
                lastSemi = currSemi; lastDot = currDot; lastComma = currComma; lastSlash = currSlash;
                lastO = currO; lastV = currV; lastEnter = currEnter; lastBack = currBack;
                lastEsc = currEsc; lastTick = currTick; lastBracketL = currBracketL; lastBracketR = currBracketR;
                lastC = currC; lastR = currR; lastW = currW; lastS = currS;
                lastH = currH; lastG = currG; lastY = currY; lastN = currN;
                lastD = currD; lastF = currF; lastA = currA; lastTab = currTab; lastShift = currShift;
                lastL = currL; lastSpace = currSpace; lastM = currM; lastCtrl = currCtrl; lastT = currT; lastB = currB;
                return;
            }
        }

        if (showHelp) {
            if (millis() < 3000) {
                showHelp = false;
            } else if (hasAnyKeyJustPressed) {
                showHelp = false;
                currSemi = currDot = currComma = currSlash = currO = currV = currEnter = currBack = currEsc = currTick = currBracketL = currBracketR = currC = currR = currW = currS = currH = currG = currY = currN = currD = currTab = currShift = currL = currSpace = false;
                justSemi = justDot = justComma = justSlash = justO = justV = justEnter = justBack = justEsc = justTick = justBracketL = justBracketR = justC = justR = justW = justS = justH = justG = justY = justN = justD = justTab = justShift = false;
                hasAnyKeyJustPressed = false;
                s_wPressStartTime = 0;
                s_wLongPressHandled = false;
            }
        }
        
        if (showListHelp) {
            if (millis() < 3000) {
                showListHelp = false;
            } else if (hasAnyKeyJustPressed) {
                showListHelp = false;
                currSemi = currDot = currComma = currSlash = currO = currV = currEnter = currBack = currEsc = currTick = currBracketL = currBracketR = currC = currR = currW = currS = currH = currG = currY = currN = currD = currTab = false;
                justSemi = justDot = justComma = justSlash = justO = justV = justEnter = justBack = justEsc = justTick = justBracketL = justBracketR = justC = justR = justW = justS = justH = justG = justY = justN = justD = justTab = false;
                hasAnyKeyJustPressed = false;
                s_wPressStartTime = 0;
                s_wLongPressHandled = false;
            }
        }

        // 长按 W 开启 WiFi 并强制扫描 SSID 切换网络 (可在主界面、卫星列表或 WiFi 界面中长按)
        if (justLongW) {
            if (appState == STATE_MAIN || appState == STATE_SAT_SELECT || appState == STATE_WIFI_SETUP) {
                LOG_I("APP", "[KEY] Long press 'W' detected -> entering WiFi setup & forced scan");
                if (appState != STATE_WIFI_SETUP) {
                    g_wifiSetupReturnState = appState;
                }
                HalWifi::disconnect();
                delay(50);
                wifi_setup_view.reset();
                wifi_setup_view.startScan();
                appState = STATE_WIFI_SETUP;
                lastW = currW;
                return;
            }
        }

        // Handle continuous keyboard input (Time Machine or Manual Location)
        static unsigned long keyHoldStartTime = 0;
        static char lastKey = 0;
        static unsigned long lastKeyRepeat = 0;
        static double s_continuousTmTarget = 0.0;
        if (lastTimeAdjustMillis == 0 && fabs(s_continuousTmTarget - (double)timeMachineOffset) > 1.0) {
            s_continuousTmTarget = (double)timeMachineOffset;
        }
        isFastForwarding = (lastTimeAdjustMillis != 0) || showRecommendations;
        static double targetFocusAlt = 0.0;
        
        if (appState == STATE_MAIN) {
            char currentKey = 0;
            if (M5Cardputer.Keyboard.isKeyPressed(KEY_TAB)) {
                // Tab key: do nothing here, handled as discrete key justTab
            }
            else if (M5Cardputer.Keyboard.isKeyPressed(',') && !showRecommendations) currentKey = ',';
            else if (M5Cardputer.Keyboard.isKeyPressed('/') && !showRecommendations) currentKey = '/';
            else if (M5Cardputer.Keyboard.isKeyPressed(';') && !showRecommendations) currentKey = ';';
            else if (M5Cardputer.Keyboard.isKeyPressed('.') && !showRecommendations) currentKey = '.';
            else if (M5Cardputer.Keyboard.isKeyPressed('-') || M5Cardputer.Keyboard.isKeyPressed('_')) currentKey = '-';
            else if (M5Cardputer.Keyboard.isKeyPressed('=') || M5Cardputer.Keyboard.isKeyPressed('+')) currentKey = '=';
            else if (M5Cardputer.Keyboard.isKeyPressed(' ')) currentKey = ' ';
            else if (M5Cardputer.Keyboard.isKeyPressed('[')) currentKey = '[';
            else if (M5Cardputer.Keyboard.isKeyPressed(']')) currentKey = ']';

            const bool isTimeMachineKeyMode = ((isSatViewMode || (!isManualLocationMode)) && !showRecommendations);
            
            auto handleContinuousKey = [&](char key) {
                if (key != ';' && key != '.') {
                    SatFocusDrawer::getInstance().hideImmediately();
                }
                if (isTimeMachineKeyMode) {
                    if (key == ',' || key == '/') {
                        lastTimeAdjustMillis = millis();
                        timeMachineOffset += (key == '/') ? 60 : -60;
                        s_continuousTmTarget = (double)timeMachineOffset;
                        g_smoothTimeMachineOffset.set((float)s_continuousTmTarget);
                    }
                    else if (key == '[') {
                        if (currentBrightness >= 32) currentBrightness -= 16;
                        else currentBrightness = 16;
                        M5Cardputer.Display.setBrightness(currentBrightness);
                    } else if (key == ']') {
                        if (currentBrightness <= 239) currentBrightness += 16;
                        else currentBrightness = 255;
                        M5Cardputer.Display.setBrightness(currentBrightness);
                    }
                } else if (isManualLocationMode) {
                    // Step size based on zoom level, finer control when zoomed in
                    float step = 1.0f / currentZoom;
                    bool locChanged = false;
                    if (key == ';') { baseUserLat += step; if (baseUserLat > 90) baseUserLat = 90; locChanged = true; }
                    else if (key == '.') { baseUserLat -= step; if (baseUserLat < -90) baseUserLat = -90; locChanged = true; }
                    else if (key == ',') { baseUserLon -= step; if (baseUserLon < -180) baseUserLon += 360; locChanged = true; }
                    else if (key == '/') { baseUserLon += step; if (baseUserLon > 180) baseUserLon -= 360; locChanged = true; }
                    else if (key == '[') { baseUserAlt -= 10.0; if (baseUserAlt < -500) baseUserAlt = -500; locChanged = true; }
                    else if (key == ']') { baseUserAlt += 10.0; if (baseUserAlt > 9000) baseUserAlt = 9000; locChanged = true; }
                    
                    if (locChanged) {
                        lockPassMutex();
                        lastPredictionBaseTime = 0; // 缓存失效
                        predictionsReady = false;
                        unlockPassMutex();
                        
                        if (pos_manager) {
                            PositionData pos = {baseUserLat, baseUserLon, baseUserAlt};
                            pos_manager->setManualPosition(pos);
                        }
                        Preferences posPrefs;
                        if (posPrefs.begin("position", false)) {
                            posPrefs.putDouble("cached_lat", baseUserLat);
                            posPrefs.putDouble("cached_lon", baseUserLon);
                            posPrefs.putDouble("cached_alt", baseUserAlt);
                            posPrefs.putBool("use_manual_pos", true);
                            posPrefs.end();
                        }
                    }
                }
                
                if (key == ' ') {
                    isImuLocked = !isImuLocked;
                }
                
                if (key == '-' || key == '_') {
                    targetZoom -= 0.2f;
                    float minLimit = 0.95f;
                    if (isSatViewMode) {
                        double visualAlt = targetFocusAlt;
                        if (visualAlt > 20000.0f) visualAlt = 20000.0f;
                        if (visualAlt < 0.0f) visualAlt = 0.0f;
                        minLimit = 62.0f / (55.0f + sqrtf(visualAlt) * 0.4f);
                    }
                    if (targetZoom < minLimit) targetZoom = minLimit;
                } else if (key == '=' || key == '+') {
                    targetZoom += 0.2f;
                    if (targetZoom > 20.0f) targetZoom = 20.0f;
                }

            };

            // 连续帧率自适应时间机器积分器：消除 30Hz 阶梯拍频抖动，长按平滑无级加速
            auto advanceContinuousTimeMachine = [&](char key, unsigned long holdMs) {
                lastTimeAdjustMillis = millis();
                float holdSec = (float)holdMs * 0.001f;
                float rateSecPerSec = 1800.0f; // 初段 30 分钟/秒，与原手感无缝衔接
                if (holdSec > 1.2f && holdSec <= 3.0f) {
                    float t = (holdSec - 1.2f) / 1.8f;
                    rateSecPerSec = 1800.0f + t * 5400.0f; // 1.2s~3.0s 柔顺升至 2 小时/秒
                } else if (holdSec > 3.0f) {
                    float t = (holdSec - 3.0f) / 2.0f;
                    if (t > 1.0f) t = 1.0f;
                    rateSecPerSec = 7200.0f + t * 7200.0f; // 3.0s 后平滑升至最高 4 小时/秒
                }
                double dir = (key == '/') ? 1.0 : -1.0;
                s_continuousTmTarget += dir * (double)rateSecPerSec * (double)renderFrameDt;
                if (s_continuousTmTarget > 315360000.0) s_continuousTmTarget = 315360000.0;
                if (s_continuousTmTarget < -315360000.0) s_continuousTmTarget = -315360000.0;
                timeMachineOffset = (int32_t)llround(s_continuousTmTarget);
                g_smoothTimeMachineOffset.set((float)s_continuousTmTarget);
            };
            
            static unsigned long keyReleaseTime = 0;
            if (currentKey != 0) {
                keyReleaseTime = 0;
                if (lastKey != currentKey) {
                    // Initial press (单次点按精确步进 ±60 秒)
                    lastKey = currentKey;
                    keyHoldStartTime = millis();
                    lastKeyRepeat = millis();
                    handleContinuousKey(currentKey);
                } else {
                    unsigned long holdMs = millis() - keyHoldStartTime;
                    if (isTimeMachineKeyMode && (currentKey == ',' || currentKey == '/')) {
                        if (holdMs > 250) {
                            advanceContinuousTimeMachine(currentKey, holdMs);
                        }
                    } else if (holdMs > 300) {
                        if (millis() - lastKeyRepeat > 33) {
                            lastKeyRepeat = millis();
                            handleContinuousKey(currentKey);
                        }
                    }
                }
            } else {
                if (lastKey != 0) {
                    if (keyReleaseTime == 0) keyReleaseTime = millis();
                    if (millis() - keyReleaseTime < 45) {
                        // 45ms 微消抖桥接按键矩阵瞬态漏扫，松手无拖泥带水感
                        unsigned long holdMs = millis() - keyHoldStartTime;
                        if (isTimeMachineKeyMode && (lastKey == ',' || lastKey == '/')) {
                            if (holdMs > 250) {
                                advanceContinuousTimeMachine(lastKey, holdMs);
                            }
                        } else if (holdMs > 300) {
                            if (millis() - lastKeyRepeat > 33) {
                                lastKeyRepeat = millis();
                                handleContinuousKey(lastKey);
                            }
                        }
                    } else {
                        lastKey = 0;
                    }
                }
            }
        } else if (appState == STATE_SERVO_TEST) {
            servo_test_view.handleContinuousInput();
        }

        // 3D 预览卡片：每帧连续处理方向键/加减键，支持长按（按帧时长积分，帧率无关）
        // 打开预览所用的 +/- 键需先松开，避免打开瞬间继续缩放
        {
            static bool s_inspectZoomArmed = false;
            static bool s_inspectWasOpen = false;
            bool inspectOpen = (appState == STATE_SAT_SELECT) && sat_select_view.is3DInspectOpen();
            if (inspectOpen && !s_inspectWasOpen) s_inspectZoomArmed = false;
            s_inspectWasOpen = inspectOpen;
            if (inspectOpen) {
                if (!currPlusKey && !currMinusKey) s_inspectZoomArmed = true;
                const float yawRate = 150.0f;   // 度/秒 (左右大范围旋转)
                const float pitchRate = 120.0f; // 度/秒 (上下大范围旋转)
                const float zoomRate = 1.4f;    // 倍率/秒
                float dYaw = 0.0f, dPitch = 0.0f;
                if (currSemi)  dPitch -= pitchRate * renderFrameDt;
                if (currDot)   dPitch += pitchRate * renderFrameDt;
                if (currComma) dYaw   -= yawRate * renderFrameDt;
                if (currSlash) dYaw   += yawRate * renderFrameDt;
                if (dYaw != 0.0f || dPitch != 0.0f) sat_select_view.rotate3DInspect(dYaw, dPitch);
                if (s_inspectZoomArmed) {
                    if (currPlusKey)  sat_select_view.zoom3DInspect(zoomRate * renderFrameDt);
                    if (currMinusKey) sat_select_view.zoom3DInspect(-zoomRate * renderFrameDt);
                }
            }
        }

        // 推荐过境事件列表专属平滑导航控制 (防止点按误触发长按，舒适匀速平滑滚动)
        if (appState == STATE_MAIN && showRecommendations && selectedPassIndex == -1) {
            // 安全边界收缩，防止因树节点收起发生越界
            if (displayTree.empty()) {
                passScrollIndex = 0;
            } else {
                if (passScrollIndex < 0) passScrollIndex = 0;
                if (passScrollIndex >= (int)displayTree.size()) {
                    passScrollIndex = (int)displayTree.size() - 1;
                }
            }

            static unsigned long s_passHoldStart = 0;
            static unsigned long s_passLastRepeat = 0;
            static char s_passActiveKey = 0;

            bool isSemiDown = M5Cardputer.Keyboard.isKeyPressed(';');
            bool isDotDown = M5Cardputer.Keyboard.isKeyPressed('.');

            if (justSemi) {
                if (passScrollIndex > 0) {
                    passScrollIndex--;
                } else if (!displayTree.empty()) {
                    passScrollIndex = (int)displayTree.size() - 1; // 向上循环到最后一项
                }
                s_passActiveKey = ';';
                s_passHoldStart = millis();
                s_passLastRepeat = millis();
            } else if (justDot) {
                if (passScrollIndex < (int)displayTree.size() - 1) {
                    passScrollIndex++;
                } else {
                    g_recBounceTrigger = 7; // 向下触底弹性冲击回弹
                }
                s_passActiveKey = '.';
                s_passHoldStart = millis();
                s_passLastRepeat = millis();
            } else if (s_passActiveKey == ';' && isSemiDown) {
                // 长按判定：按住 450ms 以上才触发连发，连发间隔 160ms (每秒约 6 行，清晰匀速，绝无飞窜)
                if (millis() - s_passHoldStart > 450 && millis() - s_passLastRepeat >= 160) {
                    s_passLastRepeat = millis();
                    if (passScrollIndex > 0) {
                        passScrollIndex--;
                    } else if (!displayTree.empty()) {
                        passScrollIndex = (int)displayTree.size() - 1;
                    }
                }
            } else if (s_passActiveKey == '.' && isDotDown) {
                if (millis() - s_passHoldStart > 450 && millis() - s_passLastRepeat >= 160) {
                    s_passLastRepeat = millis();
                    if (passScrollIndex < (int)displayTree.size() - 1) {
                        passScrollIndex++;
                    } else {
                        g_recBounceTrigger = 7;
                    }
                }
            } else if (!isSemiDown && !isDotDown) {
                s_passActiveKey = 0;
            }
        }
        
        // Handle discrete keyboard input
        if (hasAnyKeyJustPressed || justPlus || justMinus || (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) || justW) {
            if (appState == STATE_MAIN) {
                if (hasAnyKeyJustPressed && !justSemi && !justDot) {
                    SatFocusDrawer::getInstance().hideImmediately();
                }
                if (justShift) {
                    if (HardwareConfig::getInstance().isEnabled(HW_MOD_UNIT_8SERVOS)) {
                        appState = STATE_SERVO_TEST;
                        servo_test_view.reset();
                        g_imuSamplingEnabled = false;
                        delay(15);
                        gimbal.enterManualTest();
                    }
                } else if (justTab) {
                    int modCount = SantaTracker::isDecember() ? 3 : 2;
                    int nextMode = (earth_renderer->getVisualMode() + 1) % modCount;
                    earth_renderer->setVisualMode(nextMode);
                } else if (justC) {
                    if (isSatViewMode) {
                        isSatViewMode = false;
                        targetZoom = 0.95f;
                    }

                    isManualLocationMode = !isManualLocationMode;
                    if (pos_manager) {
                        if (isManualLocationMode) {
                            PositionData currentPos = {baseUserLat, baseUserLon, baseUserAlt};
                            pos_manager->setManualPosition(currentPos);
                        } else {
                            // Sync manually adjusted coordinates to main active coordinates to prevent rollback
                            PositionData manualPos = pos_manager->getPosition();
                            pos_manager->setPosition(manualPos);
                        }
                        pos_manager->enableManualPosition(isManualLocationMode);
                    }
                    Preferences posPrefs;
                    if (posPrefs.begin("position", false)) {
                        posPrefs.putBool("use_manual_pos", isManualLocationMode);
                        posPrefs.end();
                    }
                    if (!isManualLocationMode) {
                        lockPassMutex();
                        predictionsReady = false;
                        lastPredictionBaseTime = 0; // 缓存失效
                        unlockPassMutex();
                        triggerPrediction = true;
                    }
                } else if (justLongR) {
                    if (!showRecommendations && !showHelp) {
                        time_t nowSec = current_unix;
                        struct tm tmStruct;
                        gmtime_r(&nowSec, &tmStruct);
                        tmStruct.tm_mon = 11; // 12月 (0-11)
                        tmStruct.tm_mday = 24; // 24日
                        tmStruct.tm_hour = 20; // 20:00:00
                        tmStruct.tm_min = 0;
                        tmStruct.tm_sec = 0;
                        time_t targetDec24 = mktime(&tmStruct);
                        timeMachineOffset = (int32_t)(targetDec24 - current_unix);
                        g_smoothTimeMachineOffset.jump((float)timeMachineOffset);
                        lastTimeAdjustMillis = millis();

                        // 开启 Sat View 锁定圣诞老人
                        g_santaFocusMode = true;
                        isSatViewMode = true;
                        isCameraTransitioning = true;
                        targetZoom = 1.35f;

                        // 蜂鸣器发出欢快短鸣
                        M5Cardputer.Speaker.tone(1318, 120);
                        delay(120);
                        M5Cardputer.Speaker.tone(1568, 180);
                    }
                } else if (justR) {
                    if (!showRecommendations && !showHelp) {
                        // 1. 检查是否存在时间机器偏移并重置对齐现实时间
                        bool hadOffset = (timeMachineOffset != 0);
                        timeMachineOffset = 0;
                        g_smoothTimeMachineOffset.jump(0.0f);
                        lastTimeAdjustMillis = 0; // 立即退出快进保护

                        // 2. 检查手动位置是否偏离
                        bool locShifted = false;
                        if (isManualLocationMode) {
                            baseUserLat = 39.90; // Beijing default
                            baseUserLon = 116.40;
                            baseUserAlt = 0.0;
                            locShifted = true;
                            
                            if (pos_manager) {
                                PositionData pos = {baseUserLat, baseUserLon, baseUserAlt};
                                pos_manager->setManualPosition(pos);
                            }
                            Preferences posPrefs;
                            if (posPrefs.begin("position", false)) {
                                posPrefs.putDouble("cached_lat", baseUserLat);
                                posPrefs.putDouble("cached_lon", baseUserLon);
                                posPrefs.putDouble("cached_alt", baseUserAlt);
                                posPrefs.end();
                            }
                        }

                        // 3. 只要之前处于时间机器偏移状态或位置发生改变，立即刷新过境计算，严格与现实时间同步
                        if (hadOffset || locShifted) {
                            lockPassMutex();
                            lastPredictionBaseTime = 0; // 缓存失效
                            predictionsReady = false;
                            unlockPassMutex();
                            triggerPrediction = true;
                            LOG_I("APP", "Reset to real-time via 'r' key. Time aligned to reality: %u", current_unix);
                        }
                    }
                } else if (justBack) {
                    if (showRecommendations && selectedPassIndex != -1) {
                        selectedPassIndex = -1; // Back to tree
                    } else {
                        showHud = !showHud;
                    }
                } else if (justEsc || justTick) {
                    if (showRecommendations || recommendation_view.isVisible()) {
                        if (showRecommendations && selectedPassIndex != -1) {
                            selectedPassIndex = -1; // Back to tree
                        } else {
                            if (!showRecommendations) {
                                recommendation_view.forceClose(); // 若已在收缩中再次按 Esc 则直接跳回关闭
                            } else {
                                showRecommendations = false; // Close panel
                                recommendation_view.close();
                            }
                            if (predictorTaskHandle != NULL) {
                                vTaskPrioritySet(predictorTaskHandle, 1);
                            }
                        }
                    } else if (showHelp) {
                        showHelp = false;
                    } else if (isManualLocationMode) {
                        isManualLocationMode = false;
                        if (pos_manager) {
                            // Sync manually adjusted coordinates to main active coordinates to prevent rollback
                            PositionData manualPos = pos_manager->getPosition();
                            pos_manager->setPosition(manualPos);
                            pos_manager->enableManualPosition(false);
                        }
                        Preferences posPrefs;
                        if (posPrefs.begin("position", false)) {
                            posPrefs.putBool("use_manual_pos", false);
                            posPrefs.end();
                        }
                        lockPassMutex();
                        predictionsReady = false;
                        lastPredictionBaseTime = 0; // 缓存失效
                        unlockPassMutex();
                        triggerPrediction = true;
                    } else if (isSatViewMode) {
                        isSatViewMode = false;
                        targetZoom = 0.95f;
                    }

                } else if (justEnter) {
                    if (appState == STATE_MAIN && !showRecommendations) {
                        showRecommendations = true;
                        recommendation_view.open();
                        passScrollIndex = 0;
                        
                        // 首次打开面板时，默认展开“今晚”分类，并折叠其它分类
                        catExpanded[0] = true;
                        catExpanded[1] = false;
                        catExpanded[2] = false;
                        catExpanded[3] = false;
                        
                        uint32_t targetTime = current_unix + timeMachineOffset;
                        bool isCacheValid = false;
                        lockPassMutex();
                        uint32_t baseTime = 0;
                        if (predictionsReady && lastPredictionBaseTime != 0) {
                            baseTime = lastPredictionBaseTime;
                        } else if (g_orbitCalculating && g_currentPredictingBaseTime != 0) {
                            baseTime = g_currentPredictingBaseTime;
                        }
                        
                        if (baseTime != 0) {
                            int tzOffsetSec = pos_manager ? pos_manager->getTimezoneManager()->getTimezoneOffset(baseUserLat, baseUserLon) : ((int)round(baseUserLon / 15.0) * 3600);
                            uint32_t day1 = (baseTime + tzOffsetSec) / 86400;
                            uint32_t day2 = (targetTime + tzOffsetSec) / 86400;
                            if (day1 == day2 && getTonightEndUnix(baseTime) == getTonightEndUnix(targetTime)) {
                                isCacheValid = true;
                            }
                        }
                        unlockPassMutex();
                        
                        // Serial.printf("[Debug] Enter Panel: predictionsReady=%d, lastPredictionBaseTime=%u, targetTime=%u, isCacheValid=%d, g_orbitCalculating=%d, triggerPrediction=%d\n", 
                        //               predictionsReady, lastPredictionBaseTime, targetTime, isCacheValid, g_orbitCalculating, triggerPrediction);

                        bool needTrigger = !isCacheValid || (!predictionsReady && !g_orbitCalculating);
                        if (needTrigger && !g_orbitCalculating && !triggerPrediction) {
                            // Serial.printf("[Debug] Triggering calculation. needTrigger=%d, isCacheValid=%d, predictionsReady=%d\n", needTrigger, isCacheValid, predictionsReady);
                            lockPassMutex();
                            predictionsReady = false;
                            lastPredictionBaseTime = 0;
                            g_currentPredictingBaseTime = 0;
                            unlockPassMutex();
                            triggerPrediction = true;
                        }
                        
                        rebuildTree(current_unix + timeMachineOffset);
                    } else if (showRecommendations) {
                        if (selectedPassIndex != -1) {
                            // 获取当前选中的过境事件
                            lockPassMutex();
                            if (selectedPassIndex >= 0 && selectedPassIndex < (int)recommendedPasses.size()) {
                                const auto& pass = recommendedPasses[selectedPassIndex];
                                
                                // 时间机器跳转到事件开始时间 (AOS)
                                timeMachineOffset = (int32_t)pass.aosTime - (int32_t)current_unix;
                                g_smoothTimeMachineOffset.set((float)timeMachineOffset);
                                lastTimeAdjustMillis = millis(); // 触发时间防抖与挂起
                                
                                // 关闭推荐面板，直接退回 3D 地球视角观察，不改动任何追焦/视角模式
                                showRecommendations = false;
                                recommendation_view.close();
                            }
                            selectedPassIndex = -1; // 重置详情索引
                            unlockPassMutex();
                        } else {
                            // Toggle category or open detail
                            if (displayTree.empty()) {
                                passScrollIndex = 0;
                            } else if (passScrollIndex >= (int)displayTree.size()) {
                                passScrollIndex = (int)displayTree.size() - 1;
                            } else if (passScrollIndex < 0) {
                                passScrollIndex = 0;
                            }

                            if (passScrollIndex >= 0 && passScrollIndex < (int)displayTree.size()) {
                                auto& item = displayTree[passScrollIndex];
                                if (item.isCategory) {
                                    catExpanded[item.categoryIndex] = !catExpanded[item.categoryIndex];
                                    rebuildTree(current_unix + timeMachineOffset);
                                    // 展开/收起后立即安全校验边界
                                    if (displayTree.empty()) {
                                        passScrollIndex = 0;
                                    } else if (passScrollIndex >= (int)displayTree.size()) {
                                        passScrollIndex = (int)displayTree.size() - 1;
                                    }
                                } else {
                                    selectedPassIndex = item.passIndex;
                                }
                            }
                        }
                    }
                } else if (justW) {
                    LOG_I("APP", "[KEY] Short press 'W' in STATE_MAIN. NetworkActive: %d, Connected: %d", g_networkActive, HalWifi::isConnected());
                    if (!g_networkActive) {
                        if (!HalWifi::isConnected()) {
                            if (!isSystemMemorySafeForNetwork()) {
                                LOG_W("APP", "Cannot start NetworkTask from main view: insufficient memory");
                            } else {
                                manualWifiToggle = true;
                                BaseType_t res = xTaskCreatePinnedToCore(networkTask, "NetworkTask", 5120, NULL, 1, NULL, 0);
                                if (res != pdPASS) {
                                    LOG_I("APP", "Failed to create NetworkTask! Free Heap: %u", (unsigned int)ESP.getFreeHeap());
                                    downloadErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                    recentLaunchErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                    downloadFinishedMs = millis();
                                    recentLaunchDownloadFinishedMs = millis();
                                }
                            }
                        } else {
                            HalWifi::disconnect();
                        }
                    }
                } else if (justS) {
                    appState = STATE_SAT_SELECT;
                    currentSatTab = TAB_ENCYCLOPEDIA;
                    g_selectedCategoryMask = 0;
                    g_showCategoryFilterDialog = false;
                    updateEncyclopediaFilteredList();
                    entrySelectedSatellites.clear();
                    for (int i = 0; i < NUM_SATELLITES; i++) {
                        if (g_satellites[i].selected) {
                            entrySelectedSatellites.push_back(g_satellites[i].noradId);
                        }
                    }
                    entryRecentLaunchFocusMode = g_recentLaunchFocusMode;
                    entryRecentLaunchActiveBatchId = recentLaunchActiveBatchId;
                } else if (justL) {
                    appState = STATE_LANG_SELECT;
                    langSelectedIndex = (int)I18N::getLanguage();
                    DialogViews::resetLangSelectAnim(langSelectedIndex);
                } else if (justM) {
                    appState = STATE_HW_WIZARD;
                    hardware_wizard.reset();
                } else if (justH) {
                    showHelp = !showHelp;
                } else if (justG) {
                    auto& hw = HardwareConfig::getInstance();
                    bool gnssConfigured = hw.isEnabled(HW_MOD_CAP_LORA1262) || hw.isEnabled(HW_MOD_UNIT_GPSV11);
                    if (gnssConfigured && gnss) {
                        if (!gnss->isModuleInitialized()) {
                            if (hw.isEnabled(HW_MOD_CAP_LORA1262)) gnss->begin(15, 13, 115200);
                            else if (hw.isEnabled(HW_MOD_UNIT_GPSV11)) gnss->begin(1, 2, 115200);
                            gnssManualMode = true;
                            gnssTimedOut = false;
                            gnssStartTime = millis();
                        } else if (gnss->isInStandbyMode()) {
                            gnss->exitStandbyMode();
                            gnssManualMode = true;
                            gnssTimedOut = false;
                            gnssStartTime = millis();
                        } else {
                            gnss->enterStandbyMode();
                            gnssManualMode = false;
                        }
                    }
                } else if (justV) {
                    isSatViewMode = !isSatViewMode;
                    if (!isSatViewMode) {
                        g_santaFocusMode = false;
                    }
                    if (isSatViewMode) {
                        validateSatViewFocusState();
                        if (isSatViewMode) {
                            isCameraTransitioning = true;
                            if (attitude && imu) {
                                AttitudeData att = attitude->getAttitude();
                                basePitch = att.pitch;
                                baseRoll = att.roll;
                            }
                        }
                    }
                } else if (justSpace) {
                    if (attitude && imu) {
                        AttitudeData att = attitude->getAttitude();
                        basePitch = att.pitch;
                        baseRoll = att.roll;
                    }
                } else if (justSemi) {
                    if (isSatViewMode && !showRecommendations) {
                        validateSatViewFocusState();
                        if (isSatViewMode) {
                            struct FocusTarget {
                                int type; // 0 = Regular Sat, 1 = Recent Launch, 2 = Santa
                                int index;
                            };
                            std::vector<FocusTarget> targets;
                            
                            for (int i = 0; i < NUM_SATELLITES; i++) {
                                if (g_satellites[i].selected) {
                                    targets.push_back({0, i});
                                }
                            }
                            for (size_t i = 0; i < g_recentLaunches.size(); i++) {
                                if (g_recentLaunches[i].selected) {
                                    targets.push_back({1, (int)i});
                                }
                            }
                            if (SantaTracker::isDecember() && SantaTracker::isFlightPhase()) {
                                targets.push_back({2, 0});
                            }
                            
                            if (!targets.empty()) {
                                int currentIdx = -1;
                                if (g_santaFocusMode) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 2) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                } else if (g_recentLaunchFocusMode) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 1 && g_recentLaunches[targets[i].index].batchId == recentLaunchActiveBatchId) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                } else if (focusSatIndex >= 0 && focusSatIndex < NUM_SATELLITES && g_satellites[focusSatIndex].selected) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 0 && targets[i].index == focusSatIndex) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                }
                                
                                // 兜底：若之前选中的目标被取消勾选，默认从 0 号目标开始切换
                                if (currentIdx == -1) {
                                    currentIdx = 0;
                                }

                                int prevIdx = (currentIdx - 1 + targets.size()) % targets.size();
                                const auto& prevTarget = targets[prevIdx];
                                if (prevTarget.type == 2) {
                                    focusSatIndex = -1;
                                    g_recentLaunchFocusMode = false;
                                    g_santaFocusMode = true;
                                    isCameraTransitioning = true;
                                } else if (prevTarget.type == 0) {
                                    focusSatIndex = prevTarget.index;
                                    g_recentLaunchFocusMode = false;
                                    g_santaFocusMode = false;
                                    isCameraTransitioning = true;
                                } else {
                                    focusSatIndex = -1;
                                    g_recentLaunchFocusMode = true;
                                    g_santaFocusMode = false;
                                    auto& item = g_recentLaunches[prevTarget.index];
                                    recentLaunchActiveBatchId = item.batchId;
                                    initRecentLaunchCalcs(item);
                                    isCameraTransitioning = true;
                                }
                                SatFocusDrawer::getInstance().trigger(-1);
                            }
                        }
                    }
                } else if (justDot) {
                    if (isSatViewMode && !showRecommendations) {
                        validateSatViewFocusState();
                        if (isSatViewMode) {
                            struct FocusTarget {
                                int type; // 0 = Regular Sat, 1 = Recent Launch, 2 = Santa
                                int index;
                            };
                            std::vector<FocusTarget> targets;
                            
                            for (int i = 0; i < NUM_SATELLITES; i++) {
                                if (g_satellites[i].selected) {
                                    targets.push_back({0, i});
                                }
                            }
                            for (size_t i = 0; i < g_recentLaunches.size(); i++) {
                                if (g_recentLaunches[i].selected) {
                                    targets.push_back({1, (int)i});
                                }
                            }
                            if (SantaTracker::isDecember() && SantaTracker::isFlightPhase()) {
                                targets.push_back({2, 0});
                            }
                            
                            if (!targets.empty()) {
                                int currentIdx = -1;
                                if (g_santaFocusMode) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 2) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                } else if (g_recentLaunchFocusMode) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 1 && g_recentLaunches[targets[i].index].batchId == recentLaunchActiveBatchId) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                } else if (focusSatIndex >= 0 && focusSatIndex < NUM_SATELLITES && g_satellites[focusSatIndex].selected) {
                                    for (size_t i = 0; i < targets.size(); i++) {
                                        if (targets[i].type == 0 && targets[i].index == focusSatIndex) {
                                            currentIdx = (int)i;
                                            break;
                                        }
                                    }
                                }
                                
                                // 兜底：若之前选中的目标被取消勾选，默认从 0 号目标开始切换
                                if (currentIdx == -1) {
                                    currentIdx = 0;
                                }

                                int nextIdx = (currentIdx + 1) % targets.size();
                                const auto& nextTarget = targets[nextIdx];
                                if (nextTarget.type == 2) {
                                    focusSatIndex = -1;
                                    g_recentLaunchFocusMode = false;
                                    g_santaFocusMode = true;
                                    isCameraTransitioning = true;
                                } else if (nextTarget.type == 0) {
                                    focusSatIndex = nextTarget.index;
                                    g_recentLaunchFocusMode = false;
                                    g_santaFocusMode = false;
                                    isCameraTransitioning = true;
                                } else {
                                    focusSatIndex = -1;
                                    g_recentLaunchFocusMode = true;
                                    g_santaFocusMode = false;
                                    auto& item = g_recentLaunches[nextTarget.index];
                                    recentLaunchActiveBatchId = item.batchId;
                                    initRecentLaunchCalcs(item);
                                    isCameraTransitioning = true;
                                }
                                SatFocusDrawer::getInstance().trigger(1);
                            }
                        }
                    }
                }


            } else if (appState == STATE_WIFI_SETUP) {
                WifiConnectRequest req;
                bool shouldExit = false;
                if (wifi_setup_view.handleInput(justEsc, justTick, justBack, justEnter,
                                                justR, justSemi, justDot,
                                                M5Cardputer.Keyboard.keysState(),
                                                req, shouldExit)) {
                    if (shouldExit) {
                        exitWiFiSetupScreen();
                    } else if (req.triggered) {
                        if (g_wifiSetupReturnState == STATE_WIFI_SETUP) {
                            g_wifiSetupReturnState = STATE_MAIN;
                        }
                        appState = g_wifiSetupReturnState;
                        manualWifiToggle = true; // Stay connected since user explicitly set it up
                        NetworkParams* params = new NetworkParams();
                        params->ssid = req.ssid;
                        params->pass = req.pass;
                        params->channel = req.channel;
                        params->hasBssid = req.hasBssid;
                        if (req.hasBssid) {
                            memcpy(params->bssid, req.bssid, 6);
                        }
                        params->shouldSave = true;
                        
                        wifi_setup_view.reset(); // 释放扫描列表对象，瞬间归还大片连续堆内存
                        vTaskDelay(pdMS_TO_TICKS(30));
                        
                        if (g_wifiSetupReturnState == STATE_SAT_SELECT && currentSatTab == TAB_RECENT_LAUNCH) {
                            HalWifi::saveCredentials(params->ssid, params->pass, params->channel);
                            delete params;
                            recentLaunchDownloading = true;
                            recentLaunchErrorMsg = I18N::get(TXT_CONNECTING_WIFI);
                            drawSatSelectPage();
                            pushCanvasWithFilter();
                            BaseType_t res = xTaskCreatePinnedToCore(recentLaunchNetworkTask, "RecentLaunchNetworkTask", 4096, NULL, 1, NULL, 0);
                            if (res != pdPASS) {
                                LOG_I("APP", "Failed to create RecentLaunchNetworkTask! Free Heap: %u", (unsigned int)ESP.getFreeHeap());
                                recentLaunchDownloading = false;
                                recentLaunchErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                recentLaunchDownloadFinishedMs = millis();
                                if (!HalWifi::isConnected()) {
                                    HalWifi::disconnect();
                                }
                            }
                        } else {
                            BaseType_t res = xTaskCreatePinnedToCore(
                                networkTask, "NetworkTask", 5120, params, 1, NULL, 0
                            );
                            if (res != pdPASS) {
                                LOG_I("APP", "Failed to create NetworkTask! Free Heap: %u", (unsigned int)ESP.getFreeHeap());
                                delete params;
                                downloadErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                downloadFinishedMs = millis();
                                if (!HalWifi::isConnected()) {
                                    HalWifi::disconnect();
                                }
                            }
                        }
                    }
                }
            } else if (appState == STATE_SAT_SELECT) {
                if (sat_select_view.is3DInspectOpen()) {
                    if (justEsc || justBack || justTick) {
                        sat_select_view.close3DInspect();
                    } else if (justR || justSpace) {
                        sat_select_view.reset3DInspect();
                    }
                    // 方向键/加减键的长按连续旋转与缩放在每帧连续输入段处理
                } else if (showListHelp) {
                    if (justH || justEsc || justBack || justEnter || justTick) {
                        showListHelp = false;
                    }
                } else if (g_showCategoryFilterDialog) {
                    int r = g_categoryFocusIndex / 3;
                    int c = g_categoryFocusIndex % 3;
                    if (justEnter || justSpace) {
                        if (g_categoryFocusIndex == 11) {
                            // 第 11 项为“重置全部”，清空所有筛选（恢复显示全部）
                            g_tempCategoryMask = 0;
                        } else {
                            // 使用enter选中/取消对应分类
                            g_tempCategoryMask ^= (1 << g_categoryFocusIndex);
                        }
                    } else if (justEsc || justTick || justBack || justF) {
                        // 使用esc生效并关闭（Cardputer物理Esc键产生tick/27）
                        g_selectedCategoryMask = g_tempCategoryMask;
                        g_showCategoryFilterDialog = false;
                        updateEncyclopediaFilteredList();
                    } else if (justSemi) { // 上 (UP)
                        r = (r - 1 + 4) % 4;
                        g_categoryFocusIndex = r * 3 + c;
                    } else if (justDot) { // 下 (DOWN)
                        r = (r + 1) % 4;
                        g_categoryFocusIndex = r * 3 + c;
                    } else if (justComma) { // 左 (LEFT)
                        c = (c - 1 + 3) % 3;
                        g_categoryFocusIndex = r * 3 + c;
                    } else if (justSlash) { // 右 (RIGHT)
                        c = (c + 1) % 3;
                        g_categoryFocusIndex = r * 3 + c;
                    }
                } else if (justB) {
                    if (SpaceAudio::isPlaying()) {
                        SpaceAudio::stop();
                    } else if (currentSatTab == TAB_ENCYCLOPEDIA) {
                        lockSatMutex();
                        int fCount = (int)g_encyclopediaFilteredIndices.size();
                        if (satSelectedIndex >= 0 && satSelectedIndex < fCount) {
                            int realIdx = g_encyclopediaFilteredIndices[satSelectedIndex];
                            if (realIdx >= 0 && realIdx < NUM_SATELLITES) {
                                uint32_t norad = g_satellites[realIdx].noradId;
                                String name = g_satellites[realIdx].name;
                                SatIconType icon = g_satellites[realIdx].iconType;
                                unlockSatMutex();
                                SpaceAudio::playBeacon(norad, name, icon);
                            } else {
                                unlockSatMutex();
                            }
                        } else {
                            unlockSatMutex();
                        }
                    }
                } else if (justF && currentSatTab == TAB_ENCYCLOPEDIA) {
                    SpaceAudio::stop();
                    g_showCategoryFilterDialog = true;
                    g_tempCategoryMask = g_selectedCategoryMask;
                    g_categoryFocusIndex = 0;
                } else if (justTab) {
                    int modCount = SantaTracker::isDecember() ? 3 : 2;
                    int nextMode = (earth_renderer->getVisualMode() + 1) % modCount;
                    earth_renderer->setVisualMode(nextMode);
                } else if (deleteConfirmIndex >= 0 && currentSatTab == TAB_ENCYCLOPEDIA) {
                    if (deleteConfirmIndex < NUM_BUILTIN_SATELLITES) {
                        deleteConfirmIndex = -1;
                    } else if (justY) {
                        if (deleteConfirmIndex >= NUM_BUILTIN_SATELLITES && deleteConfirmIndex < NUM_SATELLITES) {
                            lockSatMutex();
                            for (int i = deleteConfirmIndex; i < NUM_SATELLITES - 1; i++) {
                                g_satellites[i] = g_satellites[i + 1];
                                g_satCaches[i] = std::move(g_satCaches[i + 1]);
                            }
                            g_satellites[NUM_SATELLITES - 1] = SatProfile();
                            g_satCaches[NUM_SATELLITES - 1].lastGeoValid = false;
                            g_satCaches[NUM_SATELLITES - 1].isVisible = false;
                            g_satCaches[NUM_SATELLITES - 1].isRadioPassing = false;
                            g_satCaches[NUM_SATELLITES - 1].cache.clearAndShrink();
                            NUM_SATELLITES--;
                            unlockSatMutex();
                            sat_select_view.releasePreviewCalc();
                            if (focusSatIndex == deleteConfirmIndex) focusSatIndex = -1;
                            else if (focusSatIndex > deleteConfirmIndex) focusSatIndex--;
                            if (satSelectedIndex >= NUM_SATELLITES) satSelectedIndex = NUM_SATELLITES;
                            saveCustomSatellites();
                            saveSelectedSatellites();
                            updateEncyclopediaFilteredList();
                        }
                        deleteConfirmIndex = -1;
                    } else if (justN || justEsc) {
                        deleteConfirmIndex = -1;
                    }
                } else if (justComma || justSlash) {
                    sat_select_view.releasePreviewCalc();
                    currentSatTab = (currentSatTab == TAB_ENCYCLOPEDIA) ? TAB_RECENT_LAUNCH : TAB_ENCYCLOPEDIA;
                    noradInput = "";
                    downloadErrorMsg = "";
                    if (currentSatTab == TAB_ENCYCLOPEDIA) {
                        if (g_recentLaunchFocusMode) {
                            g_recentLaunchFocusMode = false;
                            recentLaunchActiveBatchId = "";
                            g_repSatInitialized = false;
                            lockPassMutex();
                            predictionsReady = false;
                            lastPredictionBaseTime = 0;
                            unlockPassMutex();
                            triggerPrediction = true;
                        }
                    } else {
                        bool hasSelected = false;
                        for (auto& item : g_recentLaunches) {
                            if (item.selected) {
                                if (!hasSelected) {
                                    g_recentLaunchFocusMode = true;
                                    recentLaunchActiveBatchId = item.batchId;
                                    hasSelected = true;
                                }
                                initRecentLaunchCalcs(item);
                            }
                        }
                        if (!hasSelected) {
                            g_recentLaunchFocusMode = false;
                            recentLaunchActiveBatchId = "";
                            g_repSatInitialized = false;
                        }
                    }
                } else if (justH) {
                    showListHelp = true;
                } else if (justW || justC) {
                    if (currentSatTab == TAB_RECENT_LAUNCH) {
                        LOG_I("APP", "[KEY] Pressed %s in Recent Launch. NetworkActive: %d, FreeHeap: %u, Safe: %d",
                              justC ? "C (Force Refresh)" : "W (Refresh)", g_networkActive, (unsigned int)ESP.getFreeHeap(), isSystemMemorySafeForNetwork());
                        if (g_networkActive) {
                            recentLaunchErrorMsg = I18N::get(TXT_SYS_BUSY);
                            recentLaunchDownloadSuccess = false;
                            recentLaunchDownloadFinishedMs = millis();
                            drawSatSelectPage();
                            pushCanvasWithFilter();
                        } else if (!isSystemMemorySafeForNetwork()) {
                            markRecentLaunchPendingReboot();
                            recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "内存碎片，请重启设备" : "Low memory, please restart";
                            recentLaunchDownloadSuccess = false;
                            recentLaunchDownloadFinishedMs = millis();
                            drawSatSelectPage();
                            pushCanvasWithFilter();
                        } else if (!recentLaunchDownloading) {
                            if (justC) {
                                if (LittleFS.exists("/recent_last_update.txt")) {
                                    LittleFS.remove("/recent_last_update.txt");
                                    LOG_I("APP", "Bypassed rate limiting via physical C key");
                                }
                            }
                            manualWifiToggle = true;
                            recentLaunchDownloading = true;
                            recentLaunchErrorMsg = I18N::get(TXT_CONNECTING_WIFI);
                            drawSatSelectPage();
                            pushCanvasWithFilter();
                            BaseType_t res = xTaskCreatePinnedToCore(recentLaunchNetworkTask, "RecentLaunchNetworkTask", 4096, NULL, 1, NULL, 0);
                            if (res != pdPASS) {
                                recentLaunchDownloading = false;
                                recentLaunchErrorMsg = I18N::get(TXT_TASK_INIT_FAILED);
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                            }
                        }
                    } else {
                        int filteredCount = g_encyclopediaFilteredIndices.size();
                        int realIdx = (satSelectedIndex >= 0 && satSelectedIndex < filteredCount) ? g_encyclopediaFilteredIndices[satSelectedIndex] : -1;
                        if (justC && currentSatTab == TAB_ENCYCLOPEDIA && realIdx >= 0 && realIdx < NUM_SATELLITES) {
                            if (g_networkActive) {
                                downloadErrorMsg = I18N::get(TXT_SYS_BUSY);
                                downloadFinishedMs = millis();
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                            } else if (!isSystemMemorySafeForNetwork()) {
                                downloadErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                downloadFinishedMs = millis();
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                            } else {
                                downloadErrorMsg = I18N::get(TXT_REFRESHING_GP);
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                                BaseType_t res = xTaskCreatePinnedToCore(forceRefreshSingleSatTask, "ForceRefreshSingleSatTask", 5120, (void*)(intptr_t)realIdx, 1, NULL, 0);
                                if (res != pdPASS) {
                                    downloadErrorMsg = I18N::get(TXT_TASK_INIT_FAILED);
                                    downloadFinishedMs = millis();
                                    drawSatSelectPage();
                                    pushCanvasWithFilter();
                                }
                            }
                        } else if (!justC) { // W key: Refresh GP & Frequencies in Encyclopedia
                            if (g_networkActive) {
                                downloadErrorMsg = I18N::get(TXT_SYS_BUSY);
                                downloadFinishedMs = millis();
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                            } else if (!isSystemMemorySafeForNetwork()) {
                                downloadErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                downloadFinishedMs = millis();
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                            } else {
                                manualWifiToggle = true;
                                downloadErrorMsg = I18N::get(TXT_CONNECTING_WIFI);
                                drawSatSelectPage();
                                pushCanvasWithFilter();
                                BaseType_t res = xTaskCreatePinnedToCore(networkTask, "NetworkTask", 5120, NULL, 1, NULL, 0);
                                if (res != pdPASS) {
                                    downloadErrorMsg = I18N::get(TXT_TASK_INIT_FAILED);
                                    downloadFinishedMs = millis();
                                    drawSatSelectPage();
                                    pushCanvasWithFilter();
                                }
                            }
                        }
                    }
                } else if (currentSatTab == TAB_RECENT_LAUNCH) {
                    if (justBack || justEsc || justTick) {
                        if (recentLaunchInObjectsView) {
                            recentLaunchInObjectsView = false;
                            g_level3Objects.clear();
                            g_level3Objects.shrink_to_fit();
                        } else {
                            g_selectedCategoryMask = 0;
                            g_showCategoryFilterDialog = false;
                            sat_select_view.releasePreviewCalc();
                            updateEncyclopediaFilteredList();
                            appState = STATE_MAIN;
                            validateSatViewFocusState();
                            saveSelectedSatellites();
                        }
                    } else if (justO) {
                        if (recentLaunchInObjectsView) {
                            recentLaunchInObjectsView = false;
                            g_level3Objects.clear();
                            g_level3Objects.shrink_to_fit();
                        } else if (recentLaunchSelectedIndex >= 0 && recentLaunchSelectedIndex < (int)g_recentLaunches.size()) {
                            recentLaunchInObjectsView = true;
                            recentLaunchObjectPage = 0;
                            loadLevel3ObjectsPage(g_recentLaunches[recentLaunchSelectedIndex], 0);
                        }
                    } else if (justBracketL) {
                        if (recentLaunchInObjectsView && recentLaunchSelectedIndex >= 0) {
                            if (recentLaunchObjectPage > 0) {
                                recentLaunchObjectPage--;
                                loadLevel3ObjectsPage(g_recentLaunches[recentLaunchSelectedIndex], recentLaunchObjectPage);
                            } else {
                                g_objPageBounceTrigger = -8; // 触顶边缘横向微弹
                            }
                        }
                    } else if (justBracketR) {
                        if (recentLaunchInObjectsView && recentLaunchSelectedIndex >= 0) {
                            int maxPage = (g_recentLaunches[recentLaunchSelectedIndex].satelliteCount - 1) / 5;
                            if (recentLaunchObjectPage < maxPage) {
                                recentLaunchObjectPage++;
                                loadLevel3ObjectsPage(g_recentLaunches[recentLaunchSelectedIndex], recentLaunchObjectPage);
                            } else {
                                g_objPageBounceTrigger = 8; // 触底边缘横向微弹
                            }
                        }
                    } else if (justEnter) {
                        if (recentLaunchSelectedIndex >= 0 && recentLaunchSelectedIndex < (int)g_recentLaunches.size()) {
                            RecentLaunchItem& targetItem = g_recentLaunches[recentLaunchSelectedIndex];
                            if (!targetItem.selected) {
                                if (getTotalSelectedSatelliteCount() >= MAX_TOTAL_SELECTED_SATS) {
                                    recentLaunchErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "已达上限: 两列表最多共勾选20颗" : "Limit reached: Max 20 sats total";
                                    g_satLimitShakeTrigger = 6;
                                } else {
                                    targetItem.selected = true;
                                    recentLaunchErrorMsg = "";
                                    g_recentLaunchFocusMode = true;
                                    recentLaunchActiveBatchId = targetItem.batchId;
                                    initRecentLaunchCalcs(targetItem);
                                }
                            } else {
                                targetItem.selected = false;
                                initRecentLaunchCalcs(targetItem);
                                recentLaunchErrorMsg = "";
                                if (recentLaunchActiveBatchId == targetItem.batchId) {
                                    bool foundOther = false;
                                    for (auto& item : g_recentLaunches) {
                                        if (item.selected) {
                                            recentLaunchActiveBatchId = item.batchId;
                                            initRecentLaunchCalcs(item);
                                            foundOther = true;
                                            break;
                                        }
                                    }
                                    if (!foundOther) {
                                        g_recentLaunchFocusMode = false;
                                        recentLaunchActiveBatchId = "";
                                        g_repSatInitialized = false;
                                    }
                                } else {
                                    bool hasAny = false;
                                    for (const auto& item : g_recentLaunches) {
                                        if (item.selected) { hasAny = true; break; }
                                    }
                                    if (!hasAny) {
                                        g_recentLaunchFocusMode = false;
                                        recentLaunchActiveBatchId = "";
                                        g_repSatInitialized = false;
                                    }
                                }
                            }

                            lockPassMutex();
                            predictionsReady = false;
                            lastPredictionBaseTime = 0;
                            unlockPassMutex();
                            triggerPrediction = true;
                        }
                    } else if (justSemi) { // UP
                        if (recentLaunchSelectedIndex > 0) recentLaunchSelectedIndex--;
                        else if (!g_recentLaunches.empty()) recentLaunchSelectedIndex = g_recentLaunches.size() - 1;
                        if (recentLaunchInObjectsView) {
                            recentLaunchObjectPage = 0;
                            loadLevel3ObjectsPage(g_recentLaunches[recentLaunchSelectedIndex], 0);
                        }
                    } else if (justDot) { // DOWN
                        if (!g_recentLaunches.empty()) {
                            recentLaunchSelectedIndex = (recentLaunchSelectedIndex + 1) % g_recentLaunches.size();
                        }
                        if (recentLaunchInObjectsView) {
                            recentLaunchObjectPage = 0;
                            loadLevel3ObjectsPage(g_recentLaunches[recentLaunchSelectedIndex], 0);
                        }
                    }
                } else {
                    // TAB_ENCYCLOPEDIA
                    int filteredCount = g_encyclopediaFilteredIndices.size();
                    int totalItems = filteredCount + 1;
                    if (satSelectedIndex == filteredCount) {
                        // Inputting NORAD ID
                        if (justBack) {
                            if (noradInput.length() > 0) noradInput.remove(noradInput.length() - 1);
                            downloadErrorMsg = "";
                        } else if (justEsc || justTick) {
                            g_selectedCategoryMask = 0;
                            g_showCategoryFilterDialog = false;
                            updateEncyclopediaFilteredList();
                            appState = STATE_MAIN;
                            validateSatViewFocusState();
                        } else if (justSemi) {
                            if (satSelectedIndex > 0) satSelectedIndex--;
                            else satSelectedIndex = totalItems - 1;
                        } else if (justDot) {
                            satSelectedIndex = 0;
                        } else if (justEnter) {
                            if ((noradInput.length() == 5 || noradInput.length() == 6) && !isDownloadingCustom) {
                                if (g_networkActive) {
                                    downloadErrorMsg = I18N::get(TXT_SYS_BUSY);
                                    downloadFinishedMs = millis();
                                    drawSatSelectPage();
                                    pushCanvasWithFilter();
                                } else if (!isSystemMemorySafeForNetwork()) {
                                    downloadErrorMsg = I18N::get(TXT_LOW_MEMORY);
                                    downloadFinishedMs = millis();
                                    drawSatSelectPage();
                                    pushCanvasWithFilter();
                                } else {
                                    isDownloadingCustom = true;
                                    downloadErrorMsg = "";
                                    drawSatSelectPage();
                                    pushCanvasWithFilter();
                                    
                                    int id = noradInput.toInt();
                                    BaseType_t res = xTaskCreatePinnedToCore(downloadCustomSatTask, "DownloadCustomSatTask", 5120, (void*)(intptr_t)id, 1, NULL, 0);
                                    if (res != pdPASS) {
                                        isDownloadingCustom = false;
                                        downloadErrorMsg = I18N::get(TXT_TASK_INIT_FAILED);
                                        downloadFinishedMs = millis();
                                        drawSatSelectPage();
                                        pushCanvasWithFilter();
                                    }
                                }
                            }
                        } else {
                            for (auto c : M5Cardputer.Keyboard.keysState().word) {
                                if (c >= '0' && c <= '9' && noradInput.length() < 6) {
                                    noradInput += c;
                                    downloadErrorMsg = "";
                                }
                            }
                        }
                    } else {
                        int realIdx = (satSelectedIndex >= 0 && satSelectedIndex < filteredCount) ? g_encyclopediaFilteredIndices[satSelectedIndex] : -1;
                        if (justBack || justEsc || justTick) {
                            SpaceAudio::stop();
                            g_selectedCategoryMask = 0;
                            g_showCategoryFilterDialog = false;
                            sat_select_view.releasePreviewCalc();
                            updateEncyclopediaFilteredList();
                            appState = STATE_MAIN;
                            validateSatViewFocusState();
                            bool selectionChanged = false;
                            std::vector<int> currentSelected;
                            for (int i = 0; i < NUM_SATELLITES; i++) {
                                if (g_satellites[i].selected) {
                                    currentSelected.push_back(g_satellites[i].noradId);
                                }
                            }
                            if (g_recentLaunchFocusMode != entryRecentLaunchFocusMode ||
                                recentLaunchActiveBatchId != entryRecentLaunchActiveBatchId) {
                                selectionChanged = true;
                            } else {
                                if (currentSelected.size() != entrySelectedSatellites.size()) {
                                    selectionChanged = true;
                                } else {
                                    for (size_t i = 0; i < currentSelected.size(); i++) {
                                        if (currentSelected[i] != entrySelectedSatellites[i]) {
                                            selectionChanged = true;
                                            break;
                                        }
                                    }
                                }
                            }
                            if (selectionChanged) {
                                saveSelectedSatellites();
                                lockPassMutex();
                                predictionsReady = false;
                                lastPredictionBaseTime = 0;
                                unlockPassMutex();
                                triggerPrediction = true;
                            }
                        } else if (justEnter) {
                            if (realIdx == SantaTracker::VIRTUAL_ENC_INDEX) {
                                if (SantaTracker::isFlightPhase()) {
                                    g_santaFocusMode = true;
                                    isSatViewMode = true;
                                    isCameraTransitioning = true;
                                    targetZoom = 1.35f;
                                    appState = STATE_MAIN;
                                } else if (SantaTracker::getPhase() == SantaPhase::MISSION_COMPLETE) {
                                    Language currL = I18N::getLanguage();
                                    if (currL == LANG_ZH) downloadErrorMsg = "任务已圆满完成 (返航休整中)";
                                    else if (currL == LANG_JA) downloadErrorMsg = "任務完了 (母港休整中)";
                                    else if (currL == LANG_ES) downloadErrorMsg = "Mision cumplida (En descanso)";
                                    else downloadErrorMsg = "Mission Complete (Resting)";
                                    downloadFinishedMs = millis();
                                } else {
                                    Language currL = I18N::getLanguage();
                                    if (currL == LANG_ZH) downloadErrorMsg = "圣诞老人整备中 (12-24启航)";
                                    else if (currL == LANG_JA) downloadErrorMsg = "サンタ準備中 (12/24出発)";
                                    else if (currL == LANG_ES) downloadErrorMsg = "Papa Noel preparandose (Salida 24-Dic)";
                                    else downloadErrorMsg = "Santa preparing (Departs Dec 24)";
                                    downloadFinishedMs = millis();
                                }
                            } else if (realIdx >= 0 && realIdx < NUM_SATELLITES) {
                                if (!g_satellites[realIdx].selected) {
                                    if (getTotalSelectedSatelliteCount() >= MAX_TOTAL_SELECTED_SATS) {
                                        downloadErrorMsg = (I18N::getLanguage() == LANG_ZH) ? "已达上限: 两列表最多共勾选20颗" : "Limit reached: Max 20 sats total";
                                        g_satLimitShakeTrigger = 6;
                                    } else {
                                        lockSatMutex();
                                        g_satellites[realIdx].selected = true;
                                        syncSatCalcAndCacheLocked(realIdx);
                                        unlockSatMutex();
                                        downloadErrorMsg = "";
                                    }
                                } else {
                                    lockSatMutex();
                                    g_satellites[realIdx].selected = false;
                                    syncSatCalcAndCacheLocked(realIdx);
                                    unlockSatMutex();
                                    downloadErrorMsg = "";
                                }
                            }
                        } else if ((justPlus || justMinus) && realIdx >= 0 && realIdx < NUM_SATELLITES) {
                            lockSatMutex();
                            String sName = g_satellites[realIdx].name;
                            int sIcon = (int)g_satellites[realIdx].iconType;
                            uint16_t sCol = g_satellites[realIdx].color;
                            unlockSatMutex();
                            SpaceAudio::stop();
                            sat_select_view.open3DInspect(sName, sIcon, sCol);
                        } else if (justD && realIdx >= NUM_BUILTIN_SATELLITES && realIdx < NUM_SATELLITES) {
                            SpaceAudio::stop();
                            deleteConfirmIndex = realIdx;
                        } else if (justSemi) {
                            SpaceAudio::stop();
                            if (satSelectedIndex > 0) satSelectedIndex--;
                            else satSelectedIndex = totalItems - 1;
                        } else if (justDot) {
                            SpaceAudio::stop();
                            satSelectedIndex = (satSelectedIndex + 1) % totalItems;
                        } else if (justBracketL) {
                            g_descManualScrolled = true;
                            if (g_descManualYOffset <= 0) {
                                g_descManualYOffset = 0;
                                g_descBounceTrigger = -12; // 触顶边缘弹性下冲回弹
                            } else {
                                g_descManualYOffset -= 39;
                                if (g_descManualYOffset < 0) g_descManualYOffset = 0;
                            }
                        } else if (justBracketR) {
                            g_descManualScrolled = true;
                            if (g_descManualYOffset >= g_descMaxScroll) {
                                g_descManualYOffset = g_descMaxScroll;
                                g_descBounceTrigger = 12; // 触底边缘弹性上冲回弹
                            } else {
                                g_descManualYOffset += 39;
                                if (g_descManualYOffset > g_descMaxScroll) g_descManualYOffset = g_descMaxScroll;
                            }
                        }
                    }
                }
            } else if (appState == STATE_LANG_SELECT) {
                if (justEsc || justTick || justBack) {
                    appState = STATE_MAIN;
                } else if (justEnter) {
                    I18N::setLanguage((Language)langSelectedIndex);
                    appState = STATE_MAIN;
                } else if (justSemi) { // UP
                    langSelectedIndex = (langSelectedIndex - 1 + 4) % 4;
                } else if (justDot) { // DOWN
                    langSelectedIndex = (langSelectedIndex + 1) % 4;
                } else if (M5Cardputer.Keyboard.isKeyPressed('1')) {
                    langSelectedIndex = 0;
                } else if (M5Cardputer.Keyboard.isKeyPressed('2')) {
                    langSelectedIndex = 1;
                } else if (M5Cardputer.Keyboard.isKeyPressed('3')) {
                    langSelectedIndex = 2;
                } else if (M5Cardputer.Keyboard.isKeyPressed('4')) {
                    langSelectedIndex = 3;
                }
            } else if (appState == STATE_SERVO_TEST) {
                if (servo_test_view.handleDiscreteInput(justShift, justEsc, justTick, justBack,
                                                       justSemi, justDot, justC, justS)) {
                    g_imuSamplingEnabled = true;
                    appState = STATE_MAIN;
                }
            } else if (appState == STATE_HW_WIZARD) {
                if (hardware_wizard.handleDiscreteInput(justSemi, justDot, justComma, justSlash,
                                                       justSpace, justEnter, (justEsc || justTick || justBack),
                                                       justBracketL, justBracketR)) {
                    appState = STATE_MAIN;
                    earth_renderer->getCanvas()->setTextDatum(top_left);
                    earth_renderer->getCanvas()->clearClipRect();
                }
            }
        }

        // Save action keys state for the next frame
        lastSemi = currSemi;
        lastDot = currDot;
        lastComma = currComma;
        lastSlash = currSlash;
        lastO = currO;
        lastV = currV;
        lastEnter = currEnter;
        lastBack = currBack;
        lastEsc = currEsc;
        lastTick = currTick;
        lastBracketL = currBracketL;
        lastBracketR = currBracketR;
        lastC = currC;
        lastR = currR;
        lastW = currW;
        lastS = currS;
        lastH = currH;
        lastG = currG;
        lastY = currY;
        lastN = currN;
        lastD = currD;
        lastF = currF;
        lastA = currA;
        lastTab = currTab;
        lastShift = currShift;
        lastL = currL;
        lastSpace = currSpace;
        lastM = currM;
        lastCtrl = currCtrl;
        lastT = currT;
        lastB = currB;
        
        if (appState == STATE_WIFI_SETUP) {
            wifi_setup_view.draw(earth_renderer->getCanvas());
            pushCanvasWithFilter();
            updateChainMonoDisplay();
            
            if (wifi_setup_view.isScanning()) {
                NetworkActiveGuard netGuard; // 保护扫描期间不被 predictorTask 抢占争夺内存
                wifi_setup_view.performScan();
                M5Cardputer.update();
                lastEsc = M5Cardputer.Keyboard.isKeyPressed(27);
                lastTick = M5Cardputer.Keyboard.isKeyPressed('`');
                lastBack = M5Cardputer.Keyboard.isKeyPressed(KEY_BACKSPACE);
                lastEnter = M5Cardputer.Keyboard.isKeyPressed(KEY_ENTER);
                lastW = M5Cardputer.Keyboard.isKeyPressed('w') || M5Cardputer.Keyboard.isKeyPressed('W');
                // 扫描完成后释放了 WiFi 堆栈缓冲区，唤醒推算任务重新计算
                if (!predictionsReady) {
                    triggerPrediction = true;
                }
            }
            return;
        } else if (appState == STATE_SAT_SELECT) {
            drawSatSelectPage();
            pushCanvasWithFilter();
            updateChainMonoDisplay();
            return;
        } else if (appState == STATE_SERVO_TEST) {
            servo_test_view.draw(earth_renderer->getCanvas());
            pushCanvasWithFilter();
            updateChainMonoDisplay();
            return;
        } else if (appState == STATE_HW_WIZARD) {
            hardware_wizard.draw(earth_renderer->getCanvas());
            pushCanvasWithFilter();
            updateChainMonoDisplay();
            return;
        }
        
        // 亚秒级连续模拟时间与弹簧时间平滑引擎 (消除每秒跳帧顿挫与时间机器跳跃)
        double subsecondFraction = g_subsecondFraction;
        double continuousSimTime = (double)current_unix + subsecondFraction + (double)g_smoothTimeMachineOffset.get();
        uint32_t simTime = (uint32_t)((int64_t)current_unix + (int64_t)llround(g_smoothTimeMachineOffset.get()));
        double current_gmst = CoordTransform::getGMST(CoordTransform::unixToJulian(continuousSimTime));
        const float cosGmst = cosf((float)current_gmst);
        const float sinGmst = sinf((float)current_gmst);

        // 圣诞彩蛋任务驱动 (基于连续模拟时间)
        SantaTracker::update(continuousSimTime, baseUserLat, baseUserLon, (pos_manager && pos_manager->hasValidPosition()));
        // 若模拟时间离开 12 月，雷达色彩模式自动退回正常模式
        if (!SantaTracker::isDecember() && earth_renderer->getVisualMode() == 2) {
            earth_renderer->setVisualMode(0);
        }

        // Target camera values for smooth transitions
        double targetViewLat = 0.0;
        double targetViewLon = 0.0;
        float targetPitch = 0.0f;
        float targetRoll = 0.0f;
        float targetYaw = 0.0f;
        int targetOffsetX = 0;
        int targetOffsetY = 0;
        targetFocusAlt = 0.0;
        
        static bool prevSatViewMode = false;
        if (isSatViewMode) {
            bool hasFocalPos = false;
            GeodeticCoord focalGeo;
            if (g_santaFocusMode && SantaTracker::isDecember()) {
                float sLat = 0, sLon = 0;
                SantaTracker::getCurrentCoord(sLat, sLon);
                focalGeo = { (double)sLat, (double)sLon, 450.0 };
                hasFocalPos = true;
            }
            else if (g_recentLaunchFocusMode && focusSatIndex == -1) {
                if (propagateSatFast(g_repSatCalc, g_repSatCache.prop, continuousSimTime, cosGmst, sinGmst, true, focalGeo)) {
                    g_repSatCache.lastGeo = focalGeo;
                    g_repSatCache.lastGeoValid = true;
                    hasFocalPos = true;
                }
            }
            else if (focusSatIndex >= 0 && focusSatIndex < NUM_SATELLITES && g_satellites[focusSatIndex].selected) {
                if (g_satellites[focusSatIndex].type == SAT_TYPE_GEO_TV) {
                    double slotLon = getGeoSlotLongitude(g_satellites[focusSatIndex].noradId, g_satellites[focusSatIndex].uplinkFreq);
                    focalGeo = {0.0, slotLon, 35785.863};
                    hasFocalPos = true;
                } else {
                    std::shared_ptr<SGP4Calc> fCalc;
                    lockSatMutex();
                    fCalc = g_satellites[focusSatIndex].calc;
                    unlockSatMutex();
                    if (fCalc && propagateSatFast(*fCalc, g_satCaches[focusSatIndex].prop, continuousSimTime, cosGmst, sinGmst, true, focalGeo)) {
                        if (g_satellites[focusSatIndex].opsStatus == 'D') {
                            const double T_START = 1793852640.0;
                            const double T_IMPACT = 1793852760.0;
                            if (continuousSimTime >= T_START) {
                                float progress = (float)((continuousSimTime - T_START) / (T_IMPACT - T_START));
                                if (progress > 1.0f) progress = 1.0f;
                                const double NEMO_LAT = -48.8767;
                                const double NEMO_LON = -123.3933;
                                double dLon = NEMO_LON - focalGeo.lon;
                                while (dLon > 180.0) dLon -= 360.0;
                                while (dLon < -180.0) dLon += 360.0;
                                focalGeo.lat = focalGeo.lat * (1.0 - progress) + NEMO_LAT * progress;
                                focalGeo.lon = focalGeo.lon + dLon * progress;
                            }
                        }
                        g_satCaches[focusSatIndex].lastGeo = focalGeo;
                        g_satCaches[focusSatIndex].lastGeoValid = true;
                        hasFocalPos = true;
                    } else if (g_satellites[focusSatIndex].opsStatus == 'D') {
                        focalGeo = {-48.8767, -123.3933, 0.0};
                        g_satCaches[focusSatIndex].lastGeo = focalGeo;
                        g_satCaches[focusSatIndex].lastGeoValid = true;
                        hasFocalPos = true;
                    }
                }
            }

            
            if (hasFocalPos) {
                targetFocusAlt = focalGeo.alt;
                
                float visualAlt = targetFocusAlt;
                if (visualAlt > 20000.0f) visualAlt = 20000.0f;
                if (visualAlt < 0.0f) visualAlt = 0.0f;
                
                prevSatViewMode = true;

                if (!(attitude && imu)) {
                    targetViewLat = focalGeo.lat;
                    targetViewLon = focalGeo.lon;
                }
            } else {
                targetOffsetX = 0; targetOffsetY = 0;
                targetFocusAlt = 0;
            }
            
            targetOffsetX = 0; targetOffsetY = 0;
            if (attitude && imu && hasFocalPos) {
                if (!isImuLocked) {
                    AttitudeData att = attitude->getAttitude();
                    lockedPitch = att.pitch - basePitch;
                    lockedRoll = att.roll - baseRoll;
                }
                
                float visualAlt = targetFocusAlt;
                if (visualAlt > 20000.0f) visualAlt = 20000.0f;
                if (visualAlt < 0.0f) visualAlt = 0.0f;
                float adaptiveZoom = 62.0f / (55.0f + sqrtf(visualAlt) * 0.4f);
                
                float minZoom = adaptiveZoom;
                float t = currentZoom - minZoom;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float globeFactor = 1.0f - t;
                
                targetViewLat = focalGeo.lat - lockedPitch * globeFactor;
                targetViewLon = focalGeo.lon - lockedRoll * globeFactor;
                
                if (targetViewLat > 90.0) targetViewLat = 90.0;
                if (targetViewLat < -90.0) targetViewLat = -90.0;
                
                float zoomScale = t;
                targetPitch = -lockedPitch * zoomScale;
                targetRoll = -lockedRoll * zoomScale;
                targetYaw = 0;
                
                float maxAngle = 75.0f;
                
                if (targetPitch > maxAngle) targetPitch = maxAngle;
                if (targetPitch < -maxAngle) targetPitch = -maxAngle;
                if (targetRoll > maxAngle) targetRoll = maxAngle;
                if (targetRoll < -maxAngle) targetRoll = -maxAngle;
            }
        } else {
            prevSatViewMode = false;
            if (isManualLocationMode) {
                targetViewLat = baseUserLat;
                targetViewLon = baseUserLon;
                targetOffsetX = 0; targetOffsetY = 0;
                targetFocusAlt = 0;
            } else if (attitude && imu) {
                if (!isImuLocked) {
                    AttitudeData att = attitude->getAttitude();
                    lockedPitch = att.pitch;
                    lockedRoll = att.roll;
                }
                
                float t = currentZoom - 0.95f;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float globeFactor = 1.0f - t;
                
                targetViewLat = baseUserLat - lockedPitch * globeFactor;
                targetViewLon = baseUserLon - lockedRoll * globeFactor;
                
                if (targetViewLat > 90.0) targetViewLat = 90.0;
                if (targetViewLat < -90.0) targetViewLat = -90.0;
                
                float zoomScale = t;
                targetPitch = -lockedPitch * zoomScale;
                targetRoll = -lockedRoll * zoomScale;
                targetYaw = 0;
                targetOffsetX = 0;
                targetOffsetY = 0;
                
                float maxAngle = 75.0f;
                
                if (targetPitch > maxAngle) targetPitch = maxAngle;
                if (targetPitch < -maxAngle) targetPitch = -maxAngle;
                if (targetRoll > maxAngle) targetRoll = maxAngle;
                if (targetRoll < -maxAngle) targetRoll = -maxAngle;
            }
        }
        
        // 帧率无关指数阻尼插值（60 FPS 与 30 FPS 保持严格一致的物理阻尼时间常数）
        float zoomAlpha = 1.0f - powf(0.85f, renderFrameDt * 30.0f);
        currentZoom += (targetZoom - currentZoom) * zoomAlpha;
        earth_renderer->setZoom(currentZoom);
        
        static double smoothViewLat = baseUserLat;
        static double smoothViewLon = baseUserLon;
        static float smoothPitch = 0.0f;
        static float smoothRoll = 0.0f;
        static float smoothYaw = 0.0f;
        static float smoothOffsetX = 0.0f;
        static float smoothOffsetY = 0.0f;
        static double smoothFocusAlt = 0.0;
        
        static bool s_firstMainLoopFrame = true;
        if (s_firstMainLoopFrame) {
            s_firstMainLoopFrame = false;
            lockedPitch = 0.0f;
            lockedRoll = 0.0f;
            smoothViewLat = baseUserLat;
            smoothViewLon = baseUserLon;
            targetViewLat = baseUserLat;
            targetViewLon = baseUserLon;
            smoothPitch = 0.0f;
            smoothRoll = 0.0f;
            smoothYaw = 0.0f;
            targetPitch = 0.0f;
            targetRoll = 0.0f;
            targetYaw = 0.0f;
            if (attitude) {
                attitude->calibrateHeading();
            }
        }
        
        // Handle longitude wrap-around for interpolation
        double lonDiff = targetViewLon - smoothViewLon;
        if (lonDiff > 180.0) targetViewLon -= 360.0;
        else if (lonDiff < -180.0) targetViewLon += 360.0;
        
        float dt = 1.0f - powf(0.80f, renderFrameDt * 30.0f);
        if (isSatViewMode && !isCameraTransitioning) {
            dt = 1.0f; // 锁定特定卫星视角时直接跟随机位
        }
        
        smoothViewLat += (targetViewLat - smoothViewLat) * dt;
        smoothViewLon += (targetViewLon - smoothViewLon) * dt;
        if (smoothViewLon > 180.0) smoothViewLon -= 360.0;
        if (smoothViewLon < -180.0) smoothViewLon += 360.0;
        
        if (isCameraTransitioning && isSatViewMode) {
            double latErr = abs(targetViewLat - smoothViewLat);
            double lonErr = abs(targetViewLon - smoothViewLon);
            if (lonErr > 180.0) lonErr = 360.0 - lonErr;
            if (latErr < 0.5 && lonErr < 0.5) {
                isCameraTransitioning = false; // Transition completed
            }
        }

        smoothPitch += (targetPitch - smoothPitch) * dt;
        smoothRoll += (targetRoll - smoothRoll) * dt;
        smoothYaw += (targetYaw - smoothYaw) * dt;
        
        smoothOffsetX += (targetOffsetX - smoothOffsetX) * dt;
        smoothOffsetY += (targetOffsetY - smoothOffsetY) * dt;
        
        smoothFocusAlt += (targetFocusAlt - smoothFocusAlt) * dt;
        
        earth_renderer->setCameraFocusAlt(smoothFocusAlt);
        earth_renderer->setCenterOffset((int)smoothOffsetX, (int)smoothOffsetY);
        earth_renderer->setCameraAttitude(smoothPitch, smoothRoll, smoothYaw);
        
        double viewLat = smoothViewLat;
        double viewLon = smoothViewLon;

        // 太阳直射点帧级缓存（10秒内太阳赤纬/时角仅移动 0.04°，消除每帧 3 次重复天文解算）
        static SunPositionData s_cachedSunPos = {0.0, 0.0, 0.0, 0.0};
        static int64_t s_lastSunSimTime = -9999999LL;
        float sunEx = 1.0f, sunEy = 0.0f, sunEz = 0.0f;
        bool observerIsNight = true;
        if (sun_calc) {
            if (llabs((int64_t)simTime - s_lastSunSimTime) >= 10) {
                s_cachedSunPos = sun_calc->calculatePosition(simTime, baseUserLat, baseUserLon);
                s_lastSunSimTime = (int64_t)simTime;
            }
            earth_renderer->setSunPosition(s_cachedSunPos.subsolarLat, s_cachedSunPos.subsolarLon);

            float subLatR = (float)s_cachedSunPos.subsolarLat * (float)DEG_TO_RAD;
            float subLonR = (float)s_cachedSunPos.subsolarLon * (float)DEG_TO_RAD;
            float cosSubLat = cosf(subLatR);
            float sinSubLat = sinf(subLatR);
            sunEx = cosSubLat * cosf(subLonR);
            sunEy = cosSubLat * sinf(subLonR);
            sunEz = sinSubLat;

            float uLatR = (float)baseUserLat * (float)DEG_TO_RAD;
            float uLonR = (float)baseUserLon * (float)DEG_TO_RAD;
            float sunCosDist = sinf(uLatR) * sinSubLat + cosf(uLatR) * cosSubLat * cosf(uLonR - subLonR);
            // 民用晨昏蒙影线 (-6°): sin(-6°) = -0.10452846f
            observerIsNight = (sunCosDist < -0.10452846f);
        }

        // 帧级预计算地面观察者 ECEF 与东北天旋转基底（省去每颗卫星的 geodeticToECEF 与三角函数开销）
        ObserverFrame obsFrame;
        CoordTransform::initObserverFrame(baseUserLat, baseUserLon, baseUserAlt * 0.001, obsFrame);

        auto computeEarthShadowFactorEcef = [&](float ex, float ey, float ez) -> float {
            if (!sun_calc) return 0.0f;
            float rDotS = ex * sunEx + ey * sunEy + ez * sunEz;
            if (rDotS >= 0.0f) return 0.0f;
            float rSq = ex * ex + ey * ey + ez * ez;
            float distAxisSq = rSq - rDotS * rDotS;
            // NASA 半影区模型 (Penumbra): 本影 R_umbra=6330km, 外半影 R_penumbra=6410km
            const float rUmbraSq = 40068900.0f;    // 6330^2
            const float rPenumbraSq = 41088100.0f; // 6410^2
            if (distAxisSq <= rUmbraSq) return 1.0f;
            if (distAxisSq >= rPenumbraSq) return 0.0f;
            return 1.0f - (distAxisSq - rUmbraSq) / (rPenumbraSq - rUmbraSq);
        };

        auto checkEarthShadowEcef = [&](float ex, float ey, float ez) -> bool {
            return computeEarthShadowFactorEcef(ex, ey, ez) >= 0.5f;
        };

        auto computeApparentElFast = [&](float ex, float ey, float ez) -> float {
            float el = CoordTransform::ecefToElevationFast(obsFrame, ex, ey, ez);
            if (el > -5.0f && el < 15.0f) {
                float refr = 1.02f / tanf((el + 10.3f / (el + 5.11f)) * (float)DEG_TO_RAD);
                el += refr * (1.0f / 60.0f);
            }
            return el;
        };

        static uint32_t lastLogTime = 0;
        static bool lastWasFastForwarding = false;
        
        // 捕获刚刚停止快进的瞬间
        bool stopFastForwarding = (lastWasFastForwarding && !isFastForwarding);
        lastWasFastForwarding = isFastForwarding;

        bool shouldLogNow = (simTime != lastLogTime && (
            (!isFastForwarding && (simTime % 10 == 0)) ||
            stopFastForwarding ||
            (lastLogTime == 0)
        ));

        if (shouldLogNow && appState == STATE_MAIN) {
            lastLogTime = simTime;
            int offset = 8;
            time_t local_unix = simTime + offset * 3600;
            struct tm *ti = gmtime(&local_unix);
            log_i("--- Satellite Positions at Local Time: %04d-%02d-%02d %02d:%02d:%02d ---", 
                  ti->tm_year + 1900, ti->tm_mon + 1, ti->tm_mday, ti->tm_hour, ti->tm_min, ti->tm_sec);
        }

        static double lastContinuousSimTime = 0.0;
        bool timeChanged = (fabs(continuousSimTime - lastContinuousSimTime) > 0.002);
        if (timeChanged) {
            lastContinuousSimTime = continuousSimTime;
        }

        static uint8_t s_mainPropShard = 0;
        s_mainPropShard++;

        static std::vector<SatRenderData> sats;
        sats.clear();
        int orbitsCalculatedThisFrame = 0;
        int rlSlotIdx = 0;
        if (g_recentLaunchFocusMode) {
            for (auto& item : g_recentLaunches) {
                if (!item.selected) continue;
                rlSlotIdx++;
                
                if (item.batchId == recentLaunchActiveBatchId) {
                    if (g_repSatInitialized) {
                        bool alreadyUpdatedFocal = (isSatViewMode && focusSatIndex == -1 && g_repSatCache.prop.valid && g_repSatCache.prop.sgp4Time == continuousSimTime);
                        bool runCalculation = (!alreadyUpdatedFocal) && (timeChanged || !g_repSatCache.lastGeoValid);
                        
                        if (runCalculation) {
                            GeodeticCoord geo;
                            if (propagateSatFast(g_repSatCalc, g_repSatCache.prop, continuousSimTime, cosGmst, sinGmst, true, geo)) {
                                g_repSatCache.lastGeo = geo;
                                g_repSatCache.lastGeoValid = true;
                            } else {
                                g_repSatCache.lastGeoValid = false;
                            }
                        }
                        if (g_repSatCache.lastGeoValid && g_repSatCache.prop.valid) {
                            g_repSatCache.lastInShadow = checkEarthShadowEcef(g_repSatCache.prop.ecefX, g_repSatCache.prop.ecefY, g_repSatCache.prop.ecefZ);
                        }
                        
                        if (g_repSatCache.lastGeoValid) {
                            bool isVisible = false;
                            if (sun_calc) {
                                if (isSatViewMode) {
                                    isVisible = !g_repSatCache.lastInShadow;
                                } else {
                                    float el = computeApparentElFast(g_repSatCache.prop.ecefX, g_repSatCache.prop.ecefY, g_repSatCache.prop.ecefZ);
                                    isVisible = (observerIsNight && (el >= 10.0f) && !g_repSatCache.lastInShadow);
                                }
                            }
                            g_repSatCache.isVisible = isVisible;
                            g_repSatCache.isRadioPassing = false;
                            
                            SatRenderData data;
                            data.name = g_repSatName.c_str();
                            data.iconType = item.iconType;
                            data.currentPos = g_repSatCache.lastGeo;
                            data.continuousSimTime = continuousSimTime;
                            data.gmstRad = current_gmst;
                            data.color = TFT_CYAN;
                            data.isVisible = g_repSatCache.isVisible;
                            data.shadowFactor = computeEarthShadowFactorEcef(g_repSatCache.prop.ecefX, g_repSatCache.prop.ecefY, g_repSatCache.prop.ecefZ);
                            data.isRadioTransmitting = false;
                            data.isRecentLaunchBatch = true;
                            data.totalSatellitesInBatch = item.satelliteCount;
                            data.launchEpoch = item.epoch;
                            data.simTime = simTime;
                            
                            data.isSelected = (isSatViewMode && g_recentLaunchFocusMode);
                            data.calc = &g_repSatCalc;
                            
                            if (appState == STATE_MAIN) {
                                calculateOrbit(g_repSatCalc, simTime, g_repSatCache.cache, orbitsCalculatedThisFrame, lastTimeAdjustMillis != 0, (isSatViewMode && g_recentLaunchFocusMode));
                                data.orbitCache = &(g_repSatCache.cache);
                            } else {
                                data.orbitCache = nullptr;
                            }
                            data.lastCalcTime = g_repSatCache.cache.lastCalcTime;
                            
                            data.proxyFormation = &(item.proxyFormation);
                            data.occupancy = item.occupancy;
                            data.occupancyStartPhase = item.occupancyStartPhase;
                            data.occupancyEndPhase = item.occupancyEndPhase;
                            data.repAlongTrackPhase = item.repAlongTrackPhase;
                            data.shortName = item.shortName.c_str();
                            
                            sats.push_back(data);
                        } else {
                            g_repSatCache.isVisible = false;
                        }
                    }
                } else {
                    if (item.calc) {
                        bool runCalculation = (timeChanged || !item.cache.lastGeoValid);
                        if (runCalculation) {
                            bool forceExact = ((rlSlotIdx & 3) == (s_mainPropShard & 3));
                            GeodeticCoord geo;
                            if (propagateSatFast(*(item.calc), item.cache.prop, continuousSimTime, cosGmst, sinGmst, forceExact, geo)) {
                                item.cache.lastGeo = geo;
                                item.cache.lastInShadow = checkEarthShadowEcef(item.cache.prop.ecefX, item.cache.prop.ecefY, item.cache.prop.ecefZ);
                                item.cache.lastGeoValid = true;
                            } else {
                                item.cache.lastGeoValid = false;
                            }
                        }
                        
                        if (item.cache.lastGeoValid) {
                            bool isVisible = false;
                            if (sun_calc) {
                                if (isSatViewMode) {
                                    isVisible = !item.cache.lastInShadow;
                                } else {
                                    float el = computeApparentElFast(item.cache.prop.ecefX, item.cache.prop.ecefY, item.cache.prop.ecefZ);
                                    isVisible = (observerIsNight && (el >= 10.0f) && !item.cache.lastInShadow);
                                }
                            }
                            item.cache.isVisible = isVisible;
                            item.cache.isRadioPassing = false;
                            
                            SatRenderData data;
                            data.name = item.repSatName.c_str();
                            data.iconType = ICON_SATELLITE;
                            data.currentPos = item.cache.lastGeo;
                            data.continuousSimTime = continuousSimTime;
                            data.gmstRad = current_gmst;
                            data.color = TFT_CYAN;
                            data.isVisible = item.cache.isVisible;
                            data.shadowFactor = computeEarthShadowFactorEcef(item.cache.prop.ecefX, item.cache.prop.ecefY, item.cache.prop.ecefZ);
                            data.isRadioTransmitting = false;
                            data.isRecentLaunchBatch = true;
                            data.totalSatellitesInBatch = item.satelliteCount;
                            data.launchEpoch = item.epoch;
                            data.simTime = simTime;
                            
                            if (appState == STATE_MAIN) {
                                calculateOrbit(*(item.calc), simTime, item.cache.cache, orbitsCalculatedThisFrame, lastTimeAdjustMillis != 0, false);
                                data.orbitCache = &(item.cache.cache);
                            } else {
                                data.orbitCache = nullptr;
                            }
                            data.lastCalcTime = item.cache.cache.lastCalcTime;
                            
                            data.proxyFormation = &(item.proxyFormation);
                            data.occupancy = item.occupancy;
                            data.occupancyStartPhase = item.occupancyStartPhase;
                            data.occupancyEndPhase = item.occupancyEndPhase;
                            data.repAlongTrackPhase = item.repAlongTrackPhase;
                            data.shortName = item.shortName.c_str();
                            
                            sats.push_back(data);
                        } else {
                            item.cache.isVisible = false;
                        }
                    }
                }
            }
            
            // Render Level 3 micro satellites if active
            if (recentLaunchInObjectsView) {
                for (size_t i = 0; i < g_level3Objects.size(); i++) {
                    auto& obj = g_level3Objects[i];
                    bool runCalculation = (timeChanged || !obj.lastGeoValid);
                    
                    if (runCalculation && obj.calc) {
                        bool forceExact = (((int)i & 3) == (s_mainPropShard & 3));
                        GeodeticCoord geo;
                        if (propagateSatFast(*(obj.calc), obj.prop, continuousSimTime, cosGmst, sinGmst, forceExact, geo)) {
                            obj.lastGeo = geo;
                            obj.lastGeoValid = true;
                        } else {
                            obj.lastGeoValid = false;
                        }
                    } else if (!obj.calc) {
                        obj.lastGeoValid = false;
                    }
                    
                    if (obj.lastGeoValid) {
                        SatRenderData data;
                        data.name = obj.name.c_str();
                        data.iconType = ICON_SATELLITE;
                        data.currentPos = obj.lastGeo;
                        data.continuousSimTime = continuousSimTime;
                        data.gmstRad = current_gmst;
                        data.color = TFT_GREEN;
                        data.isVisible = true;
                        data.simTime = simTime;
                        
                        if (appState == STATE_MAIN && obj.calc) {
                            calculateOrbit(*(obj.calc), simTime, obj.cache, orbitsCalculatedThisFrame, lastTimeAdjustMillis != 0, false);
                            data.orbitCache = &(obj.cache);
                        } else {
                            data.orbitCache = nullptr;
                        }
                        
                        static String sNameCache[8];
                        if (i < 8) {
                            if (recentLaunchSelectedIndex < (int)g_recentLaunches.size()) {
                                sNameCache[i] = getShortNameForDisplay(obj.name, g_recentLaunches[recentLaunchSelectedIndex].epoch);
                            } else {
                                sNameCache[i] = obj.name;
                            }
                            data.shortName = sNameCache[i].c_str();
                        } else {
                            data.shortName = obj.name.c_str();
                        }
                        
                        sats.push_back(data);
                    }
                }
            }
        }
        
        // 单次加锁提取所有已勾选百科/自定义卫星快照（消除每帧 63 次互斥锁争抢、String 堆拷贝与 toFloat 解析）
        static String s_activeSatNames[MAX_TOTAL_SELECTED_SATS + 8];
        struct ActiveSatSnap {
            int idx;
            std::shared_ptr<SGP4Calc> calc;
            const char* namePtr;
            SatIconType icon;
            uint16_t color;
            SatelliteType type;
            uint32_t noradId;
            double geoSlotLon;
            bool hasRadio;
            char opsStatus;
        };
        ActiveSatSnap activeSnaps[MAX_TOTAL_SELECTED_SATS + 8];
        int activeSatCount = 0;
        std::shared_ptr<SGP4Calc> focusCalcKeepAlive;

        lockSatMutex();
        for (int i = 0; i < NUM_SATELLITES; i++) {
            if (!g_satellites[i].selected) {
                g_satCaches[i].lastGeoValid = false;
                g_satCaches[i].isVisible = false;
                g_satCaches[i].isRadioPassing = false;
                continue;
            }
            if (activeSatCount < (int)(sizeof(activeSnaps) / sizeof(activeSnaps[0]))) {
                int slot = activeSatCount++;
                ActiveSatSnap& s = activeSnaps[slot];
                s.idx = i;
                s.calc = g_satellites[i].calc;
                if (s_activeSatNames[slot] != g_satellites[i].name) {
                    s_activeSatNames[slot] = g_satellites[i].name;
                }
                s.namePtr = s_activeSatNames[slot].c_str();
                s.icon = g_satellites[i].iconType;
                s.color = g_satellites[i].color;
                s.type = g_satellites[i].type;
                s.noradId = g_satellites[i].noradId;
                s.geoSlotLon = (s.type == SAT_TYPE_GEO_TV) ? getGeoSlotLongitude(s.noradId, g_satellites[i].uplinkFreq) : 0.0;
                const char* dlStr = g_satellites[i].downlinkFreq.c_str();
                bool validDl = (dlStr && dlStr[0] != '\0' && atof(dlStr) > 0.0);
                s.hasRadio = validDl || (s.type == SAT_TYPE_HAM) || (s.type == SAT_TYPE_WEATHER) || (s.noradId == 25544);
                s.opsStatus = g_satellites[i].opsStatus;
            }
        }
        unlockSatMutex();

        for (int k = activeSatCount; k < (int)(sizeof(s_activeSatNames) / sizeof(s_activeSatNames[0])); k++) {
            if (s_activeSatNames[k].length() > 0) {
                s_activeSatNames[k] = String();
            }
        }

        for (int slot = 0; slot < activeSatCount; slot++) {
            const ActiveSatSnap& s = activeSnaps[slot];
            int i = s.idx;
            bool isFocusedThisSat = (isSatViewMode && (focusSatIndex == i) && !g_recentLaunchFocusMode);

            if (s.type == SAT_TYPE_GEO_TV) {
                if (timeChanged || !g_satCaches[i].lastGeoValid) {
                    GeodeticCoord geo = {0.0, s.geoSlotLon, 35785.863};
                    ECEFCoord ecef = CoordTransform::geodeticToECEF(geo);
                    g_satCaches[i].prop.ecefX = (float)ecef.x;
                    g_satCaches[i].prop.ecefY = (float)ecef.y;
                    g_satCaches[i].prop.ecefZ = (float)ecef.z;
                    g_satCaches[i].prop.ecefVx = 0.0f;
                    g_satCaches[i].prop.ecefVy = 0.0f;
                    g_satCaches[i].prop.ecefVz = 0.0f;
                    g_satCaches[i].prop.valid = true;
                    g_satCaches[i].lastGeo = geo;
                    g_satCaches[i].lastInShadow = checkEarthShadowEcef((float)ecef.x, (float)ecef.y, (float)ecef.z);
                    g_satCaches[i].lastGeoValid = true;
                }
            } else if (s.calc) {
                bool alreadyUpdatedFocal = (isFocusedThisSat && g_satCaches[i].prop.valid && g_satCaches[i].prop.sgp4Time == continuousSimTime);
                if (!alreadyUpdatedFocal && (timeChanged || !g_satCaches[i].lastGeoValid)) {
                    bool forceExact = isFocusedThisSat || ((slot & 3) == (s_mainPropShard & 3));
                    GeodeticCoord geo;
                    if (propagateSatFast(*s.calc, g_satCaches[i].prop, continuousSimTime, cosGmst, sinGmst, forceExact, geo)) {
                        if (s.opsStatus == 'D') {
                            // 受控再入航天器（如 Swift）：模拟在 11-05 12:24 ~ 12:26 期间受控脱轨变轨与俯冲坠落
                            // 1793852640 = 2026-11-05 12:24:00 (北京时间)
                            // 1793852760 = 2026-11-05 12:26:00 (北京时间再入撞击时刻)
                            const double T_START = 1793852640.0;
                            const double T_IMPACT = 1793852760.0;
                            if (continuousSimTime >= T_START) {
                                float progress = (float)((continuousSimTime - T_START) / (T_IMPACT - T_START));
                                if (progress > 1.0f) progress = 1.0f;
                                // 高度从 ~150km 快速俯冲至 0km
                                geo.alt = 150.0 * (1.0 - (double)(progress * progress));
                                if (geo.alt < 0.0) geo.alt = 0.0;
                                // 经纬度顺畅引导至南太平洋尼莫点 (-48.8767, -123.3933)
                                const double NEMO_LAT = -48.8767;
                                const double NEMO_LON = -123.3933;
                                double dLon = NEMO_LON - geo.lon;
                                while (dLon > 180.0) dLon -= 360.0;
                                while (dLon < -180.0) dLon += 360.0;
                                geo.lat = geo.lat * (1.0 - progress) + NEMO_LAT * progress;
                                geo.lon = geo.lon + dLon * progress;
                                while (geo.lon > 180.0) geo.lon -= 360.0;
                                while (geo.lon < -180.0) geo.lon += 360.0;
                            }
                        }
                        g_satCaches[i].lastGeo = geo;
                        g_satCaches[i].lastGeoValid = true;
                    } else if (s.opsStatus == 'D') {
                        // SGP4 轨道在 12:26 以后终止，航天器已完成受控再入，永久安息在南太平洋尼莫点海面
                        g_satCaches[i].lastGeo.alt = 0.0;
                        g_satCaches[i].lastGeo.lat = -48.8767;
                        g_satCaches[i].lastGeo.lon = -123.3933;
                        g_satCaches[i].lastGeoValid = true;
                    } else {
                        g_satCaches[i].lastGeoValid = false;
                    }
                }
                if (g_satCaches[i].lastGeoValid && g_satCaches[i].prop.valid) {
                    g_satCaches[i].lastInShadow = checkEarthShadowEcef(g_satCaches[i].prop.ecefX, g_satCaches[i].prop.ecefY, g_satCaches[i].prop.ecefZ);
                }
            } else {
                g_satCaches[i].lastGeoValid = false;
            }

            if (g_satCaches[i].lastGeoValid) {
                bool isVisible = false;
                bool isRadioPassing = false;
                if (sun_calc) {
                    float el = computeApparentElFast(g_satCaches[i].prop.ecefX, g_satCaches[i].prop.ecefY, g_satCaches[i].prop.ecefZ);
                    if (s.hasRadio && el >= 0.0f) {
                        isRadioPassing = true;
                    }
                    if (s.type == SAT_TYPE_GEO_TV || s.opsStatus == 'D') {
                        isVisible = true;
                    } else if (isSatViewMode) {
                        isVisible = !g_satCaches[i].lastInShadow;
                    } else {
                        isVisible = (observerIsNight && (el >= 10.0f) && !g_satCaches[i].lastInShadow);
                    }
                }
                g_satCaches[i].isVisible = isVisible;
                g_satCaches[i].isRadioPassing = isRadioPassing;

                if (shouldLogNow && appState == STATE_MAIN) {
                    log_i("[%s] Lat: %.2f, Lon: %.2f, Alt: %.1f km, Shadow: %s, Visible: %s, Radio: %s", 
                          s.namePtr, 
                          g_satCaches[i].lastGeo.lat, 
                          g_satCaches[i].lastGeo.lon, 
                          g_satCaches[i].lastGeo.alt, 
                          g_satCaches[i].lastInShadow ? "YES" : "NO",
                          g_satCaches[i].isVisible ? "YES" : "NO",
                          g_satCaches[i].isRadioPassing ? "ACTIVE" : "OFF");
                }

                SatRenderData data;
                data.name = s.namePtr;
                data.iconType = s.icon;
                data.currentPos = g_satCaches[i].lastGeo;
                data.continuousSimTime = continuousSimTime;
                data.gmstRad = current_gmst;
                data.color = s.color;
                data.isVisible = g_satCaches[i].isVisible;
                data.shadowFactor = computeEarthShadowFactorEcef(g_satCaches[i].prop.ecefX, g_satCaches[i].prop.ecefY, g_satCaches[i].prop.ecefZ);
                data.isRadioTransmitting = g_satCaches[i].isRadioPassing;
                data.isSelected = (isSatViewMode && (focusSatIndex == i));
                data.opsStatus = s.opsStatus;
                if (data.isSelected && s.calc) {
                    focusCalcKeepAlive = s.calc;
                    data.calc = focusCalcKeepAlive.get();
                } else {
                    data.calc = nullptr;
                }
                data.simTime = simTime;

                if (appState == STATE_MAIN && s.type != SAT_TYPE_GEO_TV && s.calc) {
                    calculateOrbit(*s.calc, simTime, g_satCaches[i].cache, orbitsCalculatedThisFrame, lastTimeAdjustMillis != 0, isFocusedThisSat);
                    data.orbitCache = &(g_satCaches[i].cache);
                } else {
                    data.orbitCache = nullptr;
                }

                sats.push_back(data);
            } else {
                g_satCaches[i].isVisible = false;
                g_satCaches[i].isRadioPassing = false;
            }
        }
        
        // =======================================================================
        // 自动过境无线电监听与调度 (RadioManager Autonomous Satellite Radio Patrol)
        // =======================================================================
        updateRadioTrackingPipeline(current_unix + timeMachineOffset, timeMachineOffset);

        // Update 3-axis Gimbal Targets (时间机器滚动调节期间暂停同步巡天扫描，防止 90 步 SGP4 搜索尖峰)
        if (lastTimeAdjustMillis == 0 && HardwareConfig::getInstance().isEnabled(HW_MOD_UNIT_8SERVOS) && gimbal.isOnline() && appState != STATE_SERVO_TEST) {
            GimbalTrackingPipeline::update(current_unix + timeMachineOffset);
        }
        
        // Render scene
        double renderUserLat = baseUserLat;
        if (isManualLocationMode && ((millis() / 500) % 2 == 0)) {
            renderUserLat = 999.0; // Blink marker by putting it off-planet
        }
        bool isGnssSearching = (gnss && gnss->isModuleInitialized() && !gnss->isInStandbyMode() && gnss->getStatus() != GNSS_STATUS_LOCKED);
        earth_renderer->setGnssSearching(isGnssSearching);
        earth_renderer->setObserverConstrained(!isSatViewMode);
        earth_renderer->setFastForwarding(isFastForwarding);
        earth_renderer->setUnixTime(continuousSimTime);
        // =======================================================================
        // 空间站专属太空行走 (EVA Spacewalk) 自动检测与时序状态机
        // 条件：视角锁定 (Sat View) + 焦点为空间站 + 放大倍率 >= 1.6 + 未操作时间机器
        // 持续 8 秒后自动触发宇航员出舱，历时约 11 秒，冷却 45 秒
        // =======================================================================
        bool isEvaEligible = false;
        if (isSatViewMode && focusSatIndex >= 0 && focusSatIndex < NUM_SATELLITES && !g_recentLaunchFocusMode) {
            if (g_satellites[focusSatIndex].iconType == ICON_STATION) {
                if (currentZoom >= 1.6f && timeMachineOffset == 0 && lastTimeAdjustMillis == 0) {
                    isEvaEligible = true;
                }
            }
        }

        static uint32_t s_evaEligibleStart = 0;
        static uint32_t s_evaAnimStart = 0;
        static uint32_t s_evaLastEnd = 0;
        uint32_t nowEvaMs = millis();

        if (isEvaEligible) {
            if (s_evaAnimStart != 0) {
                uint32_t elapsed = nowEvaMs - s_evaAnimStart;
                if (elapsed < 26000) {
                    float evaProgress = (float)elapsed / 26000.0f;
                    earth_renderer->setEvaState(true, evaProgress);
                } else {
                    s_evaAnimStart = 0;
                    s_evaEligibleStart = 0;
                    s_evaLastEnd = nowEvaMs;
                    earth_renderer->setEvaState(false, 0.0f);
                }
            } else {
                earth_renderer->setEvaState(false, 0.0f);
                if (s_evaLastEnd == 0 || (nowEvaMs - s_evaLastEnd > 45000)) {
                    if (s_evaEligibleStart == 0) {
                        s_evaEligibleStart = nowEvaMs;
                    } else if (nowEvaMs - s_evaEligibleStart >= 8000) {
                        s_evaAnimStart = nowEvaMs;
                        earth_renderer->setEvaState(true, 0.0f);
                    }
                }
            }
        } else {
            s_evaEligibleStart = 0;
            s_evaAnimStart = 0;
            earth_renderer->setEvaState(false, 0.0f);
        }

        earth_renderer->render(viewLat, viewLon, renderUserLat, baseUserLon, sats);
        
        // Ensure canvas font and datum matches default state for HUD rendering
        earth_renderer->getCanvas()->setFont(I18N::getFont());
        earth_renderer->getCanvas()->setTextDatum(top_left);
        earth_renderer->getCanvas()->clearClipRect();
        
        // Draw coordinate overlay
        if (!showRecommendations && !recommendation_view.isVisible() && !showHelp && (appState == STATE_MAIN || appState == STATE_LANG_SELECT) && showHud) {
            earth_renderer->getCanvas()->setTextSize(1);
            
            char latDir = baseUserLat >= 0 ? 'N' : 'S';
            char lonDir = baseUserLon >= 0 ? 'E' : 'W';
            double alt = baseUserAlt;
            if (gnss && gnss->getStatus() == GNSS_STATUS_LOCKED) {
                alt = gnss->getData().altitude;
                baseUserAlt = alt; // Keep in sync
            }
            
            char latStr[20], lonStr[20], altStr[16];
            if (isManualLocationMode) {
                snprintf(latStr, sizeof(latStr), "%c%.2f*", latDir, abs(baseUserLat));
                snprintf(lonStr, sizeof(lonStr), "%c%.2f*", lonDir, abs(baseUserLon));
                earth_renderer->getCanvas()->setTextColor(TFT_CYAN);
            } else if (!gnssLocationFixed) {
                snprintf(latStr, sizeof(latStr), "%c%.2f?", latDir, abs(baseUserLat));
                snprintf(lonStr, sizeof(lonStr), "%c%.2f?", lonDir, abs(baseUserLon));
                earth_renderer->getCanvas()->setTextColor(TFT_ORANGE);
            } else {
                snprintf(latStr, sizeof(latStr), "%c%.2f", latDir, abs(baseUserLat));
                snprintf(lonStr, sizeof(lonStr), "%c%.2f", lonDir, abs(baseUserLon));
                earth_renderer->getCanvas()->setTextColor(TFT_GREEN);
            }
            snprintf(altStr, sizeof(altStr), "%.0fm", alt);
            
            earth_renderer->getCanvas()->drawString(latStr, 5, 5);
            earth_renderer->getCanvas()->drawString(lonStr, 5, 17);
            earth_renderer->getCanvas()->setTextColor(TFT_LIGHTGRAY);
            earth_renderer->getCanvas()->drawString(altStr, 5, 29);
        }
        
        if (showHelp && appState == STATE_MAIN) {
            DialogViews::drawHelpDialog(earth_renderer->getCanvas());
        }
        
        if (showRecommendations || recommendation_view.isVisible()) {
            recommendation_view.draw(earth_renderer->getCanvas());
        }
        
        // Draw Time Machine at bottom right
        if ((appState == STATE_MAIN || appState == STATE_LANG_SELECT) && showHud && !showHelp && !showRecommendations) {
            char timeStr[32];
            int tzOffsetSec = pos_manager ? pos_manager->getTimezoneManager()->getTimezoneOffset(baseUserLat, baseUserLon) : ((int)round(baseUserLon / 15.0) * 3600);
            time_t local_t = (time_t)simTime + tzOffsetSec;
            struct tm *ptm = gmtime(&local_t);
            snprintf(timeStr, sizeof(timeStr), "%02d-%02d %02d:%02d", ptm->tm_mon+1, ptm->tm_mday, ptm->tm_hour, ptm->tm_min);
            
            earth_renderer->getCanvas()->setTextSize(1);
            if (timeMachineOffset != 0) {
                earth_renderer->getCanvas()->setTextColor(TFT_YELLOW);
            } else {
                earth_renderer->getCanvas()->setTextColor(TFT_WHITE);
            }
            int textWidth = earth_renderer->getCanvas()->textWidth(timeStr);
            earth_renderer->getCanvas()->drawString(timeStr, 238 - textWidth, 125);
            
            if (isSatViewMode) {
                uint16_t satColor = TFT_WHITE;
                bool hasSatInfo = false;
                
                std::shared_ptr<SGP4Calc> currentCalcHolder;
                SGP4Calc* currentCalc = nullptr;
                const TemePropState* focusProp = nullptr;
                SatelliteType currentType = SAT_TYPE_VISUAL;
                int currentNoradId = 0;
                String downlinkFreq = "";
                String geoUplinkSlot = "";
                
                if (focusSatIndex >= 0 && focusSatIndex < NUM_SATELLITES) {
                    lockSatMutex();
                    satColor = g_satellites[focusSatIndex].color;
                    currentCalcHolder = g_satellites[focusSatIndex].calc;
                    currentCalc = currentCalcHolder.get();
                    currentType = g_satellites[focusSatIndex].type;
                    currentNoradId = g_satellites[focusSatIndex].noradId;
                    downlinkFreq = g_satellites[focusSatIndex].downlinkFreq;
                    if (currentType == SAT_TYPE_GEO_TV) {
                        geoUplinkSlot = g_satellites[focusSatIndex].uplinkFreq;
                    }
                    unlockSatMutex();
                    focusProp = &g_satCaches[focusSatIndex].prop;
                    hasSatInfo = true;
                } else if (g_recentLaunchFocusMode) {
                    double ageDays = 30.0;
                    lockSatMutex();
                    if (!g_recentLaunches.empty()) {
                        for (const auto& item : g_recentLaunches) {
                            if (item.batchId == recentLaunchActiveBatchId) {
                                if (item.epoch > 0 && simTime >= item.epoch) {
                                    ageDays = (double)(simTime - item.epoch) / 86400.0;
                                }
                                break;
                            }
                        }
                    }
                    unlockSatMutex();
                    
                    uint16_t baseCol = TFT_WHITE;
                    if (ageDays <= 2.0) baseCol = TFT_WHITE;
                    else if (ageDays <= 14.0) baseCol = 0x07FF; // TFT_CYAN
                    else if (ageDays >= 365.0) baseCol = earth_renderer->getCanvas()->color565(150, 150, 150);
                    
                    satColor = baseCol;
                    currentCalc = &g_repSatCalc;
                    focusProp = &g_repSatCache.prop;
                    hasSatInfo = true;
                }
                
                if (g_santaFocusMode && SantaTracker::isDecember()) {
                    Language currL = I18N::getLanguage();
                    earth_renderer->getCanvas()->setFont(I18N::getFont());
                    earth_renderer->getCanvas()->setTextColor(earth_renderer->getCanvas()->color565(255, 70, 70));
                    const char* satViewStr = (currL == LANG_ZH) ? "视角锁定" : ((currL == LANG_JA) ? "視点固定" : ((currL == LANG_ES) ? "Vista sat" : "Sat View"));
                    earth_renderer->getCanvas()->drawString(satViewStr, 180, 5);

                    float sLat = 0, sLon = 0;
                    SantaTracker::getCurrentCoord(sLat, sLon);
                    GeodeticCoord sGeo = { (double)sLat, (double)sLon, 450.0 };
                    ECEFCoord sEcef = CoordTransform::geodeticToECEF(sGeo);
                    float azF = 0, elF = 0, distF = 0;
                    CoordTransform::ecefToTopocentricFast(obsFrame, (float)sEcef.x, (float)sEcef.y, (float)sEcef.z, azF, elF, distF);

                    earth_renderer->getCanvas()->setTextColor(earth_renderer->getCanvas()->color565(255, 80, 80));
                    char azBuf[32];
                    char elBuf[32];
                    char distBuf[32];
                    if (currL == LANG_ZH) {
                        snprintf(azBuf, sizeof(azBuf), "方位: %03.0f°", azF);
                        snprintf(elBuf, sizeof(elBuf), "仰角: %02.0f°", elF);
                        snprintf(distBuf, sizeof(distBuf), "距离: %.0fkm", distF);
                    } else if (currL == LANG_JA) {
                        snprintf(azBuf, sizeof(azBuf), "方位: %03.0f°", azF);
                        snprintf(elBuf, sizeof(elBuf), "仰角: %02.0f°", elF);
                        snprintf(distBuf, sizeof(distBuf), "距離: %.0fkm", distF);
                    } else {
                        snprintf(azBuf, sizeof(azBuf), "Az : %03.0f°", azF);
                        snprintf(elBuf, sizeof(elBuf), "El : %02.0f°", elF);
                        snprintf(distBuf, sizeof(distBuf), "Dist: %.0fkm", distF);
                    }
                    earth_renderer->getCanvas()->drawString(azBuf, 5, 91);
                    earth_renderer->getCanvas()->drawString(elBuf, 5, 103);
                    earth_renderer->getCanvas()->drawString(distBuf, 5, 115);
                } else if (hasSatInfo && (currentCalc != nullptr || currentType == SAT_TYPE_GEO_TV)) {
                    Language currL = I18N::getLanguage();
                    bool isZh = (currL == LANG_ZH);
                    earth_renderer->getCanvas()->setFont(I18N::getFont());
                    earth_renderer->getCanvas()->setTextColor(satColor);
                    const char* satViewStr = (currL == LANG_ZH) ? "视角锁定" : ((currL == LANG_JA) ? "視点固定" : ((currL == LANG_ES) ? "Vista sat" : "Sat View"));
                    earth_renderer->getCanvas()->drawString(satViewStr, 180, 5);

                    double az = 0, el = 0, dist = 0, range_rate = 0, skew = 0;
                    bool hasValidPos = false;
                    
                    if (currentType == SAT_TYPE_GEO_TV) {
                        double slotLon = getGeoSlotLongitude(currentNoradId, geoUplinkSlot);
                        GeodeticCoord geo;
                        ECEFCoord ecef;
                        TopocentricCoord topo;
                        calculateGeoSatPosition(slotLon, baseUserLat, baseUserLon, baseUserAlt, geo, ecef, topo, skew);
                        az = topo.az; el = topo.el; dist = topo.range; range_rate = 0.0;
                        hasValidPos = true;
                    } else if (focusProp && focusProp->valid) {
                        // 直接由当帧已解算的 ECEF 位置与科里奥利速度矢量解析计算方位仰角与瞬时径向多普勒，省去 2 次冗余 SGP4
                        float azF = 0.0f, elF = 0.0f, distF = 0.0f;
                        CoordTransform::ecefToTopocentricFast(obsFrame, focusProp->ecefX, focusProp->ecefY, focusProp->ecefZ, azF, elF, distF);
                        az = (double)azF;
                        el = (double)elF;
                        dist = (double)distF;
                        if (distF > 0.001f) {
                            float dx = focusProp->ecefX - obsFrame.ecefX;
                            float dy = focusProp->ecefY - obsFrame.ecefY;
                            float dz = focusProp->ecefZ - obsFrame.ecefZ;
                            range_rate = (double)((dx * focusProp->ecefVx + dy * focusProp->ecefVy + dz * focusProp->ecefVz) / distF);
                        }
                        hasValidPos = true;
                    } else if (currentCalc != nullptr) {
                        GeodeticCoord tmpGeo;
                        TemePropState tmpProp;
                        if (propagateSatFast(*currentCalc, tmpProp, continuousSimTime, cosGmst, sinGmst, true, tmpGeo)) {
                            float azF = 0.0f, elF = 0.0f, distF = 0.0f;
                            CoordTransform::ecefToTopocentricFast(obsFrame, tmpProp.ecefX, tmpProp.ecefY, tmpProp.ecefZ, azF, elF, distF);
                            az = (double)azF; el = (double)elF; dist = (double)distF;
                            if (distF > 0.001f) {
                                float dx = tmpProp.ecefX - obsFrame.ecefX;
                                float dy = tmpProp.ecefY - obsFrame.ecefY;
                                float dz = tmpProp.ecefZ - obsFrame.ecefZ;
                                range_rate = (double)((dx * tmpProp.ecefVx + dy * tmpProp.ecefVy + dz * tmpProp.ecefVz) / distF);
                            }
                            hasValidPos = true;
                        }
                    }
                    
                    if (hasValidPos) {
                        earth_renderer->getCanvas()->setTextColor(satColor);
                        
                        char azBuf[32];
                        char elBuf[32];
                        if (isZh) {
                            sprintf(azBuf, "方位: %03d°", (int)az);
                            sprintf(elBuf, "仰角: %02d°", (int)el);
                        } else {
                            sprintf(azBuf, "Az : %03d°", (int)az);
                            sprintf(elBuf, "El : %02d°", (int)el);
                        }
                        
                        if (currentType == SAT_TYPE_GEO_TV) {
                            earth_renderer->getCanvas()->drawString(azBuf, 5, 84);
                            earth_renderer->getCanvas()->drawString(elBuf, 5, 96);
                            
                            char skewBuf[32];
                            char bandBuf[32];
                            if (isZh) {
                                sprintf(skewBuf, "极化角: %+.1f°", skew);
                                sprintf(bandBuf, "下行: %s", downlinkFreq.length() > 0 ? downlinkFreq.c_str() : "广播");
                            } else {
                                sprintf(skewBuf, "Skew: %+.1f°", skew);
                                sprintf(bandBuf, "Rx  : %s", downlinkFreq.length() > 0 ? downlinkFreq.c_str() : "Bcast");
                            }
                            earth_renderer->getCanvas()->drawString(skewBuf, 5, 108);
                            earth_renderer->getCanvas()->drawString(bandBuf, 5, 120);
                        } else if (currentType == SAT_TYPE_SPACE_STATION && currentNoradId == 25544) {
                            double freq_aprs = 145.825;
                            double freq_sstv = 145.800;
                            double shift_aprs = (freq_aprs * -range_rate / 299792.458) * 1000.0;
                            double shift_sstv = (freq_sstv * -range_rate / 299792.458) * 1000.0;
                            
                            earth_renderer->getCanvas()->drawString(azBuf, 5, 84);
                            earth_renderer->getCanvas()->drawString(elBuf, 5, 96);
                            
                            char rx1Buf[32];
                            char rx2Buf[32];
                            if (isZh) {
                                sprintf(rx1Buf, "下行1: %07.3f", freq_aprs + shift_aprs/1000.0);
                                sprintf(rx2Buf, "下行2: %07.3f", freq_sstv + shift_sstv/1000.0);
                            } else {
                                sprintf(rx1Buf, "Rx1: %07.3f", freq_aprs + shift_aprs/1000.0);
                                sprintf(rx2Buf, "Rx2: %07.3f", freq_sstv + shift_sstv/1000.0);
                            }
                            earth_renderer->getCanvas()->drawString(rx1Buf, 5, 108);
                            earth_renderer->getCanvas()->drawString(rx2Buf, 5, 120);
                        } else {
                            bool hasFreq = ((currentType == SAT_TYPE_HAM || currentType == SAT_TYPE_WEATHER) && downlinkFreq.length() > 0);
                            int startY = hasFreq ? 91 : 104;
                            earth_renderer->getCanvas()->drawString(azBuf, 5, startY);
                            earth_renderer->getCanvas()->drawString(elBuf, 5, startY + 13);
                            
                            if (hasFreq) {
                                double freq_mhz = downlinkFreq.toDouble();
                                double shift_khz = (freq_mhz * -range_rate / 299792.458) * 1000.0;
                                char freqBuf[32];
                                if (isZh) {
                                    sprintf(freqBuf, "下行: %s (%+.1f)", downlinkFreq.c_str(), shift_khz);
                                } else {
                                    sprintf(freqBuf, "Rx : %s (%+.1f)", downlinkFreq.c_str(), shift_khz);
                                }
                                earth_renderer->getCanvas()->drawString(freqBuf, 5, startY + 26);
                            }
                        }
                    }
                }
            }

        // Sat View 模式下焦点飞行器右侧抽屉预览列表
        if (isSatViewMode || SatFocusDrawer::getInstance().isVisible()) {
            SatFocusDrawer::getInstance().draw(earth_renderer->getCanvas());
        }

        if (appState == STATE_LANG_SELECT) {
            drawLangSelectDialog(earth_renderer->getCanvas());
        }

        // 居中顶部 Toast 弹窗渲染 (仅在收到卫星无线电数据包时弹出，5秒自动淡出)
        if (RadioManager::getInstance().hasActiveToast()) {
            auto c = earth_renderer->getCanvas();
            if (c) {
                String toast = RadioManager::getInstance().getToastText();
                float alpha = RadioManager::getInstance().getToastAlpha();
                if (alpha > 0.05f) {
                    c->setFont(&fonts::Font0);
                    c->setTextSize(1);
                    int tw = c->textWidth(toast.c_str()) + 16;
                    int th = 16;
                    int tx = (240 - tw) / 2;
                    int ty = 4;
                    uint16_t boxBg = (alpha > 0.5f) ? 0x0841 : 0x0000;
                    uint16_t borderCol = (alpha > 0.5f) ? 0x07FF : 0x2965;
                    uint16_t textCol = (alpha > 0.5f) ? 0x07E0 : 0x03E0;
                    c->fillRoundRect(tx, ty, tw, th, 4, boxBg);
                    c->drawRoundRect(tx, ty, tw, th, 4, borderCol);
                    c->setTextDatum(MC_DATUM);
                    c->setTextColor(textCol, boxBg);
                    c->drawString(toast.c_str(), tx + tw / 2, ty + th / 2);
                    c->setTextDatum(top_left);
                }
            }
        }
    }
    
    pushCanvasWithFilter();

    // Update Chain Mono Display (dynamic interval: 100ms normally)
    updateChainMonoDisplay();
}
}
