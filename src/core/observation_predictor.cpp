#include "observation_predictor.h"
#include "sgp4_calc.h"
#include "sun_calculator.h"
#include "moon_calculator.h"
#include <math.h>
#include <algorithm>
#include <esp_task_wdt.h>

namespace {
uint32_t parseTleEpoch(const String& line1) {
    if (line1.length() < 32) return 0;
    String yrStr = line1.substring(18, 20);
    String dayStr = line1.substring(20, 32);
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

int parseTleLaunchYear(const String& line1) {
    if (line1.length() < 11) return 0;
    String yrStr = line1.substring(9, 11);
    int yr = yrStr.toInt();
    return (yr < 57) ? (2000 + yr) : (1900 + yr);
}

int getYearFromUnix(uint32_t unix_ts) {
    int year = 1970;
    while (true) {
        bool isLeap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        uint32_t secondsInYear = isLeap ? 366 * 86400 : 365 * 86400;
        if (unix_ts < secondsInYear) break;
        unix_ts -= secondsInYear;
        year++;
    }
    return year;
}

String getCommonPrefix(const String& name) {
    int idx = name.indexOf('-');
    if (idx == -1) idx = name.indexOf(' ');
    if (idx != -1) {
        return name.substring(0, idx);
    }
    return name;
}
}

#define DEG_TO_RAD 0.017453292519943295769236907684886
#define RAD_TO_DEG 57.295779513082320876798154814105

ObservationPredictor::ObservationPredictor(double userLat, double userLon, double userAlt, PositionManager* pm) {
    _userLat = userLat;
    _userLon = userLon;
    _userAlt = userAlt;
    _pm = pm;
}

int ObservationPredictor::calculateScore(float maxElevation, float visibleDuration, float maxBrightness) {
    int score = 1;
    
    // Base score by magnitude
    if (maxBrightness <= -1.5) score += 3;
    else if (maxBrightness <= 1.0) score += 2;
    else if (maxBrightness <= 3.0) score += 1;
    
    // Elevation bonus
    if (maxElevation >= 40) score += 1;
    
    // Penalty for very low or short passes
    if (maxElevation < 20) score -= 2;
    if (visibleDuration < 120) score -= 1;
    
    if (score > 5) score = 5;
    if (score < 1) score = 1;
    
    return score;
}

int ObservationPredictor::calculateRadioScore(float maxElevation, float duration) {
    int score = 1;
    if (maxElevation >= 65.0f) {
        score = 4;
    } else if (maxElevation >= 40.0f) {
        score = 3;
    } else if (maxElevation >= 25.0f) {
        score = 2;
    } else {
        score = 1;
    }
    
    // 通联窗口时长裕量与大仰角加成
    if (duration >= 480.0f && maxElevation >= 25.0f) {
        score += 1;
    }
    if (maxElevation >= 75.0f) {
        score += 1;
    }
    
    if (score > 5) score = 5;
    if (score < 1) score = 1;
    return score;
}

std::vector<PassEvent> ObservationPredictor::predictPasses(const TLEData& tle, double stdMag, uint32_t startTime, int daysToPredict, bool isRadioTarget, int maxPasses) {
    std::vector<PassEvent> passes;
    if (maxPasses <= 0) maxPasses = 4;
    passes.reserve(maxPasses + 1);
    
    // If the standard magnitude is very dim, it will never be visible to the naked eye (limit is 8.5)
    // We bypass calculation for visual satellites, but amateur radio satellites are allowed (day/night RF window)
    if (stdMag >= 8.5 && !isRadioTarget) {
        return passes;
    }
    
    SGP4Calc sgp4;
    sgp4.init(tle);
    
    // 快速评估卫星物理轨道周期。如果大于 12 小时（如地球同步/地球静止卫星），
    // 它们对地面观测者几乎是静止的，不存在常规意义上的快速过境。
    // 直接返回空列表，从源头上杜绝 7 天过境微调计算（10秒步长下达 6 万次循环）霸占 CPU 触发 Task WDT Watchdog 崩溃。
    double periodSec = 5400.0;
    double teme_x = 0, teme_y = 0, teme_z = 0;
    double vx = 0, vy = 0, vz = 0;
    if (sgp4.getTEME(startTime, teme_x, teme_y, teme_z, vx, vy, vz)) {
        if (!std::isnan(teme_x) && !std::isnan(teme_y) && !std::isnan(teme_z) &&
            !std::isinf(teme_x) && !std::isinf(teme_y) && !std::isinf(teme_z) &&
            !std::isnan(vx) && !std::isnan(vy) && !std::isnan(vz) &&
            !std::isinf(vx) && !std::isinf(vy) && !std::isinf(vz)) {
            
            double r = sqrt(teme_x * teme_x + teme_y * teme_y + teme_z * teme_z);
            double v = sqrt(vx * vx + vy * vy + vz * vz);
            double mu = 398600.4418; // 地球重力常数 km^3/s^2
            
            if (r > 0.1) {
                double inv_a = 2.0 / r - (v * v) / mu;
                if (inv_a > 0.0) {
                    double a = 1.0 / inv_a;
                    double calculatedPeriod = 2.0 * M_PI * sqrt((a * a * a) / mu);
                    if (!std::isnan(calculatedPeriod) && !std::isinf(calculatedPeriod) && calculatedPeriod > 10.0) {
                        periodSec = calculatedPeriod;
                    }
                }
            }
        }
    }
    
    if (periodSec > 12.0 * 3600.0) {
        return passes;
    }
    
    SunCalculator sunCalc(_pm);
    
    uint32_t endTime = startTime + daysToPredict * 24 * 3600;
    uint32_t stepSeconds = 240; // Optimize: Increase coarse step to 240 seconds (4 minutes)
    
    bool inPass = false;
    PassEvent currentPass;
    currentPass.aosTime = 0;
    currentPass.maxBrightness = 99.0;
    
    GeodeticCoord observerPos = {_userLat, _userLon, _userAlt / 1000.0};
    
    // Pre-calculate observer ECEF constants to save CPU time during loops
    const double PI_VAL = 3.14159265358979323846;
    ECEFCoord obsECEF = CoordTransform::geodeticToECEF(observerPos);
    double lat_rad = observerPos.lat * PI_VAL / 180.0;
    double lon_rad = observerPos.lon * PI_VAL / 180.0;
    double sin_lat = sin(lat_rad);
    double cos_lat = cos(lat_rad);
    double sin_lon = sin(lon_rad);
    double cos_lon = cos(lon_rad);
    
    extern volatile bool triggerPrediction;
    extern volatile bool cancelPrediction;
    
    int iterations = 0;
    uint32_t t = startTime - 20 * 60; // 往前退 20 分钟以捕获正在发生的过境
    bool isRewinding = false;
    uint32_t rewindAnchor = 0;
    uint32_t lastRewindAnchor = 0;

    // 太阳位置 60s 缓存，消除精扫阶段每 10s 重复解算天文历表的巨大开销
    uint32_t cachedSunSec = 0xFFFFFFFF;
    SunPositionData cachedSunPos;
    double cachedSubLatR = 0, cachedSubLonR = 0;
    double cachedSinSubLat = 0, cachedCosSubLat = 0;
    double cachedSunDirX = 0, cachedSunDirY = 0, cachedSunDirZ = 0;
    bool cachedIsNight = false;

    auto updateSunCache = [&](uint32_t timeSec) {
        uint32_t minuteBucket = timeSec / 60;
        if (minuteBucket != cachedSunSec) {
            cachedSunSec = minuteBucket;
            cachedSunPos = sunCalc.calculatePosition(timeSec, _userLat, _userLon);
            cachedIsNight = (cachedSunPos.altitude < -6.0);
            cachedSubLatR = cachedSunPos.subsolarLat * DEG_TO_RAD;
            cachedSubLonR = cachedSunPos.subsolarLon * DEG_TO_RAD;
            cachedSinSubLat = sin(cachedSubLatR);
            cachedCosSubLat = cos(cachedSubLatR);
            cachedSunDirX = cachedCosSubLat * cos(cachedSubLonR);
            cachedSunDirY = cachedCosSubLat * sin(cachedSubLonR);
            cachedSunDirZ = cachedSinSubLat;
        }
    };
    
    while (t <= endTime) {
        if (triggerPrediction || cancelPrediction) return passes;
        
        iterations++;
        // 每 64 次轨道积分让出 2ms 给 Core 0 的 SPI DMA/WiFi 及 Core 1 渲染 Cache 窗口，消除后台计算时的交互卡顿
        if ((iterations & 63) == 0) {
            esp_task_wdt_reset();
            vTaskDelay(2);
            if (ESP.getFreeHeap() < 4500 || ESP.getMaxAllocHeap() < 1200) {
                break; // 堆内存安全熔断：及时刹车，防止底层 STL 申请内存失败抛出 bad_alloc 崩溃
            }
        }

        // 白昼加速过滤：对于纯目视卫星（非无线电目标），地面太阳高度角 >= -3.0° 时绝无裸眼可见过境可能
        // 直接安全大步跳过白昼，消除白天无意义的 SGP4 运算与过境精扫
        if (!isRadioTarget && !inPass && stepSeconds > 10) {
            updateSunCache(t);
            if (cachedSunPos.altitude >= -3.0) {
                t += 480; // 白昼大步跨进 8 分钟
                continue;
            }
        }
        
        double tx, ty, tz;
        if (!sgp4.getTEMEFast(t, tx, ty, tz)) {
            t += stepSeconds;
            continue;
        }
        
        double gmst = CoordTransform::getGMST(CoordTransform::unixToJulian(t));
        ECEFCoord ecef = CoordTransform::temeToECEF(tx, ty, tz, gmst);
        
        // Fast geometric filtering: calculate the Up component of topocentric coordinates directly in ECEF.
        // This is mathematically equivalent to the ENU 'Up' vector without calculating East/North, Range, or Angles.
        double dx = ecef.x - obsECEF.x;
        double dy = ecef.y - obsECEF.y;
        double dz = ecef.z - obsECEF.z;
        double up = cos_lat * cos_lon * dx + cos_lat * sin_lon * dy + sin_lat * dz;
        
        if (!inPass) {
            if (stepSeconds > 10) {
                // If the up component is negative, the satellite is strictly below the horizon (el < 0).
                // We bypass all expensive double-precision calculations (sqrt, asin, atmospheric refraction).
                if (up < 0.0) {
                    t += stepSeconds;
                    continue;
                }
                
                // Potential pass candidate: rewind and start fine calculation (10s intervals)
                if (t > lastRewindAnchor) {
                    rewindAnchor = t;
                    lastRewindAnchor = t;
                    t -= stepSeconds;
                    stepSeconds = 10;
                    isRewinding = true;
                    continue;
                }
            }
            
            // Fine-grained step calculation: compute real elevation
            double range = sqrt(dx*dx + dy*dy + dz*dz);
            double el = asin(up / range) * 180.0 / PI_VAL;
            
            // Atmospheric refraction compensation
            if (el > -5.0 && el < 15.0) {
                double r = 1.02 / tan((el + 10.3 / (el + 5.11)) * DEG_TO_RAD);
                el += r / 60.0;
            }
            
            // If elevation falls below 0, handle based on rewind window to prevent lockups.
            if (el < 0.0) {
                if (isRewinding && t < rewindAnchor) {
                    // Still in the rewind window, keep searching at fine step
                    t += stepSeconds;
                    continue;
                }
                stepSeconds = 240;
                isRewinding = false;
                t += stepSeconds;
                continue;
            }
            
            // AOS condition: reaches horizon (el >= 0.0 degrees)
            if (el >= 0.0) {
                double east  = -sin_lon * dx + cos_lon * dy;
                double north = -sin_lat * cos_lon * dx - sin_lat * sin_lon * dy + cos_lat * dz;
                double az = atan2(east, north) * 180.0 / PI_VAL;
                if (az < 0.0) az += 360.0;
                
                inPass = true;
                currentPass.satName = tle.name;
                currentPass.aosTime = t;
                currentPass.startAz = az;
                currentPass.maxElevTime = t;
                currentPass.maxElevation = el;
                currentPass.maxAz = az;
                currentPass.maxBrightness = 99.0;
                currentPass.isVisible = false;
                currentPass.visibleDuration = 0;
            }
            
            t += stepSeconds;
        } else {
            // Under pass calculation: stepSeconds is always 10 here
            double range = sqrt(dx*dx + dy*dy + dz*dz);
            double el = asin(up / range) * 180.0 / PI_VAL;
            
            // Atmospheric refraction compensation
            if (el > -5.0 && el < 15.0) {
                double r = 1.02 / tan((el + 10.3 / (el + 5.11)) * DEG_TO_RAD);
                el += r / 60.0;
            }
            
            // LOS condition: drops below 0 degrees elevation
            if (el < 0.0) {
                inPass = false;
                stepSeconds = 240; // Reset back to coarse step
                isRewinding = false;
                
                double east  = -sin_lon * dx + cos_lon * dy;
                double north = -sin_lat * cos_lon * dx - sin_lat * sin_lon * dy + cos_lat * dz;
                double az = atan2(east, north) * 180.0 / PI_VAL;
                if (az < 0.0) az += 360.0;
                
                // 关键修正：确保所有物理过境（包括地影与白天过境，如哈勃）均拥有准确的物理落山时刻与落山方位
                if (currentPass.losTime == 0 || !currentPass.isVisible) {
                    currentPass.losTime = t;
                    currentPass.endAz = az;
                }

                // 轨道几何死区加速跳步：LEO 卫星落山后正飞往地球背面，至少 55% 周期内（约 50 分钟）不可能再次升空
                uint32_t orbitSkipSec = (periodSec >= 4800.0 && periodSec <= 7200.0) ? (uint32_t)(periodSec * 0.55) : 0;
                
                if (currentPass.maxElevation >= 10.0f) {
                    // Populate basic satellite-wide tracking info for post-processors
                    if (tle.line1.length() >= 14) {
                        String batchStr = tle.line1.substring(9, 14);
                        strncpy(currentPass.launchBatch, batchStr.c_str(), sizeof(currentPass.launchBatch) - 1);
                        currentPass.launchBatch[sizeof(currentPass.launchBatch) - 1] = '\0';
                    }
                    currentPass.epoch = parseTleEpoch(tle.line1);

                    // 1. 优先判定肉眼光学目视过境 (Visual Observation Pass)
                    // 当满足暗夜可见 (isVisible)、窗口 > 30s 且星等在肉眼极限内 (<= 6.5 等) 时，
                    // 无论是否搭载无线电载荷，对地面观测者而言均属于稀缺且震撼的光学肉眼过境！
                    bool isVisualObservation = (currentPass.isVisible && currentPass.visibleDuration > 30 && currentPass.maxBrightness <= 6.5f);

                    if (isVisualObservation) {
                        currentPass.isRadioPass = false;
                        MoonCalculator moonCalc(_pm);
                        MoonPositionData moonPos = moonCalc.calculatePosition(currentPass.maxElevTime, _userLat, _userLon);
                        
                        double theta_deg = 999.0;
                        if (moonPos.altitude > 0.0) {
                            double el1_rad = currentPass.maxElevation * DEG_TO_RAD;
                            double el2_rad = moonPos.altitude * DEG_TO_RAD;
                            double az1_rad = currentPass.maxAz * DEG_TO_RAD;
                            double az2_rad = moonPos.azimuth * DEG_TO_RAD;

                            double cos_theta_val = sin(el1_rad) * sin(el2_rad) + cos(el1_rad) * cos(el2_rad) * cos(az1_rad - az2_rad);
                            if (cos_theta_val > 1.0) cos_theta_val = 1.0;
                            if (cos_theta_val < -1.0) cos_theta_val = -1.0;
                            theta_deg = acos(cos_theta_val) * RAD_TO_DEG;
                        }

                        // 2. 识别单星关键事件类型 (BRIGHT_PASS / ZENITH_PASS / RECENT_LAUNCH / MOON_PASS / LONG_PASS)
                        uint8_t evType = 0;
                        int evBonus = 0;
                        String evTitle = "";
                        String evDesc = "";
                        
                        // Check RECENT_LAUNCH (新发射 14 天以内)
                        int launchYear = parseTleLaunchYear(tle.line1);
                        int currentYear = getYearFromUnix(startTime);
                        
                        if (launchYear == currentYear && startTime >= currentPass.epoch && (startTime - currentPass.epoch) <= 14 * 86400) {
                            int ageDays = (startTime - currentPass.epoch) / 86400;
                            evType = 7;
                            evBonus = 3;
                            evTitle = "Recent Launch";
                            evDesc = "Newly launched satellite (Age: " + String(ageDays) + " days)";
                        }
                        // Check MOON_PASS (掠月)
                        else if (moonPos.altitude > 0.0 && theta_deg <= 3.0) {
                            evType = 6;
                            evBonus = 2;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "Close pass by the Moon (Separation: %.1f°)", theta_deg);
                            evTitle = "Moon Pass";
                            evDesc = buf;
                        }
                        // Check BRIGHT_PASS (极亮星等 <= 0.0，如 ISS / Tiangong，优先归类为亮星过境)
                        else if (currentPass.maxBrightness <= 0.0) {
                            evType = 3;
                            evBonus = 2;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "Exceptionally bright in the sky (Mag: %.1f)", currentPass.maxBrightness);
                            evTitle = "Bright Pass";
                            evDesc = buf;
                        }
                        // Check ZENITH_PASS (大仰角天顶过境)
                        else if (currentPass.maxElevation >= 70.0) {
                            evType = 1;
                            evBonus = 1;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "Passes nearly directly overhead (Max El: %.1f°)", currentPass.maxElevation);
                            evTitle = "Zenith Pass";
                            evDesc = buf;
                        }
                        // Check BRIGHT_PASS (常规亮星过境 <= 1.5)
                        else if (currentPass.maxBrightness <= 1.5) {
                            evType = 3;
                            evBonus = 2;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "Exceptionally bright in the sky (Mag: %.1f)", currentPass.maxBrightness);
                            evTitle = "Bright Pass";
                            evDesc = buf;
                        }
                        // Check LONG_PASS (长窗口可见过境)
                        else if (currentPass.visibleDuration >= 300.0) {
                            evType = 2;
                            evBonus = 1;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "Visible for an extended duration (%.1f min)", currentPass.visibleDuration / 60.0);
                            evTitle = "Long Pass";
                            evDesc = buf;
                        }
                        
                        currentPass.eventType = evType;
                        currentPass.eventBonus = evBonus;
                        currentPass.eventTitle = evTitle;
                        currentPass.eventDesc = evDesc;
                        
                        currentPass.baseScore = calculateScore(currentPass.maxElevation, currentPass.visibleDuration, currentPass.maxBrightness);
                        currentPass.score = currentPass.baseScore + evBonus;
                        
                        // 若该目视目标同时也具备业余无线电通联能力，给予复合价值加成
                        if (isRadioTarget && currentPass.maxElevation >= 30.0f) {
                            currentPass.score += 1;
                        }
                        
                        // Apply brightness capping to suppress dim satellites to high ratings
                        if (currentPass.maxBrightness > 4.0) {
                            if (currentPass.score > 2) currentPass.score = 2;
                        } else if (currentPass.maxBrightness > 3.0) {
                            if (currentPass.score > 3) currentPass.score = 3;
                        } else if (currentPass.maxBrightness > 1.5) {
                            if (currentPass.score > 4) currentPass.score = 4;
                        }
                        
                        if (currentPass.score > 5) currentPass.score = 5;
                        if (currentPass.score < 1) currentPass.score = 1;
                    } else if (isRadioTarget && currentPass.maxElevation >= 15.0f) {
                        // 2. 纯业余无线电通联过境：白天或夜间地影中无光学可见性，全天候按天线仰角与窗口时长推荐
                        currentPass.isRadioPass = true;
                        currentPass.eventType = 8;
                        currentPass.eventTitle = "Radio Pass";
                        float durSec = (float)(currentPass.losTime - currentPass.aosTime);
                        char buf[64];
                        snprintf(buf, sizeof(buf), "Radio window (El: %.0f°, %.1f min)", currentPass.maxElevation, durSec / 60.0f);
                        currentPass.eventDesc = buf;
                        
                        currentPass.baseScore = calculateRadioScore(currentPass.maxElevation, durSec);
                        currentPass.score = currentPass.baseScore;
                    } else {
                        // Pass in daytime or Earth shadow (e.g. Hubble)
                        currentPass.score = 1;
                    }
                    
                    // 推荐过境事件中，无光学亮度的事件减去 1 颗星（保底 1 颗星）
                    // 业余无线电卫星不受光学可见性影响，不进行无光学亮度惩罚扣星
                    if (!currentPass.isRadioPass && (!currentPass.isVisible || currentPass.maxBrightness >= 98.0f)) {
                        if (currentPass.score > 1) {
                            currentPass.score -= 1;
                            currentPass.baseScore = currentPass.score;
                        }
                    }
                    
                    if (currentPass.losTime >= startTime) {
                        // 仅记录有效的无线电通联过境，或者光学目视可见过境（白天与夜间地影不可见的纯目视过境予以丢弃，节约内存）
                        if (currentPass.isRadioPass || currentPass.isVisible) {
                            if ((int)passes.size() < maxPasses) {
                                passes.push_back(currentPass);
                            } else {
                                // 已经达到单星收集上限：在已有过境中找到评分最低（或仰角最低）的项进行优质置换
                                size_t minIdx = 0;
                                for (size_t k = 1; k < passes.size(); ++k) {
                                    if (passes[k].score < passes[minIdx].score || 
                                       (passes[k].score == passes[minIdx].score && passes[k].maxElevation < passes[minIdx].maxElevation)) {
                                        minIdx = k;
                                    }
                                }
                                if (currentPass.score > passes[minIdx].score ||
                                   (currentPass.score == passes[minIdx].score && currentPass.maxElevation > passes[minIdx].maxElevation)) {
                                    passes[minIdx] = currentPass;
                                }
                            }
                        }
                    }
                }
                
                t += (orbitSkipSec > 0) ? orbitSkipSec : stepSeconds;
                continue;
            }
            
            // Update max elevation
            if (el > currentPass.maxElevation) {
                currentPass.maxElevation = el;
                currentPass.maxElevTime = t;
                double east  = -sin_lon * dx + cos_lon * dy;
                double north = -sin_lat * cos_lon * dx - sin_lat * sin_lon * dy + cos_lat * dz;
                double az = atan2(east, north) * 180.0 / PI_VAL;
                if (az < 0.0) az += 360.0;
                currentPass.maxAz = az;
            }
            
            // 3. Visibility Check (复用 60 秒太阳历表缓存)
            updateSunCache(t);
            bool isNight = cachedIsNight;
            
            // Precise Earth Umbra Shadow Check (Using Fast Spherical Approximation instead of WGS84)
            double dist_sat = sqrt(ecef.x*ecef.x + ecef.y*ecef.y + ecef.z*ecef.z);
            double latR = asin(ecef.z / dist_sat);
            double lonR = atan2(ecef.y, ecef.x);
            
            double cos_theta_val = cachedSinSubLat*sin(latR) + cachedCosSubLat*cos(latR)*cos(lonR - cachedSubLonR);
            bool satIlluminated = true;
            if (cos_theta_val < 0) {
                // Angle between satellite and sun > 90 deg. Check conical shadow approximation.
                double earthRadius = 6378.137;
                double shadow_dist = dist_sat * sqrt(1.0 - cos_theta_val * cos_theta_val);
                if (shadow_dist < earthRadius) {
                    satIlluminated = false; // Eclipsed by Earth
                }
            }
            
            if (isNight && satIlluminated && el >= 10.0) {
                if (currentPass.visibleDuration == 0) {
                    // True AOS for optical visibility (exiting shadow or reaching 10 deg)
                    currentPass.aosTime = t;
                    double east  = -sin_lon * dx + cos_lon * dy;
                    double north = -sin_lat * cos_lon * dx - sin_lat * sin_lon * dy + cos_lat * dz;
                    double az = atan2(east, north) * 180.0 / PI_VAL;
                    if (az < 0.0) az += 360.0;
                    currentPass.startAz = az;
                }
                currentPass.isVisible = true;
                currentPass.visibleDuration += stepSeconds;
                
                // Track true LOS for optical visibility (entering shadow or dropping below 10 deg)
                currentPass.losTime = t;
                
                double east  = -sin_lon * dx + cos_lon * dy;
                double north = -sin_lat * cos_lon * dx - sin_lat * sin_lon * dy + cos_lat * dz;
                double az = atan2(east, north) * 180.0 / PI_VAL;
                if (az < 0.0) az += 360.0;
                currentPass.endAz = az;
                
                // Calculate phase angle and magnitude
                double sunDirX = cachedSunDirX;
                double sunDirY = cachedSunDirY;
                double sunDirZ = cachedSunDirZ;
                
                // Vector from satellite to observer (ECEF)
                double satToObsX = obsECEF.x - ecef.x;
                double satToObsY = obsECEF.y - ecef.y;
                double satToObsZ = obsECEF.z - ecef.z;
                
                // Normalize satToObs
                double distObs = sqrt(satToObsX*satToObsX + satToObsY*satToObsY + satToObsZ*satToObsZ);
                satToObsX /= distObs;
                satToObsY /= distObs;
                satToObsZ /= distObs;
                
                double dotProd = sunDirX * satToObsX + sunDirY * satToObsY + sunDirZ * satToObsZ;
                if (dotProd > 1.0) dotProd = 1.0;
                if (dotProd < -1.0) dotProd = -1.0;
                double phaseAngle = acos(dotProd);
                
                double term = sin(phaseAngle) + (PI - phaseAngle) * cos(phaseAngle);
                if (term < 0.001) term = 0.001; // prevent log of 0
                
                double mag = stdMag + 5.0 * log10(range / 1000.0) - 2.5 * log10(term);
                
                // Atmospheric extinction correction
                if (el > 0.0) {
                    double sinEl = sin(el * DEG_TO_RAD);
                    double airMass = 1.0 / (sinEl + 0.15 * pow(el + 3.825, -1.253));
                    mag += 0.18 * airMass;
                }
                
                if (mag < currentPass.maxBrightness) {
                    currentPass.maxBrightness = mag;
                }
            }
            
            t += stepSeconds;
        }
    }
    
    return passes;
}

void ObservationPredictor::postProcessEvents(std::vector<PassEvent>& passes, uint32_t startTime) {
    if (passes.empty()) return;

    // 1. CONSTELLATION_TRAIN (星座列车)
    struct BatchInfo {
        std::vector<size_t> passIndices;
        std::vector<String> uniqueNames;
    };
    std::vector<std::pair<String, BatchInfo>> batchGroups;

    for (size_t i = 0; i < passes.size(); ++i) {
        const auto& p = passes[i];
        if (strlen(p.launchBatch) > 0 && (startTime >= p.epoch && (startTime - p.epoch) <= 14 * 86400)) {
            String batchStr = String(p.launchBatch);
            bool found = false;
            for (auto& bg : batchGroups) {
                if (bg.first == batchStr) {
                    bg.second.passIndices.push_back(i);
                    if (std::find(bg.second.uniqueNames.begin(), bg.second.uniqueNames.end(), p.satName) == bg.second.uniqueNames.end()) {
                        bg.second.uniqueNames.push_back(p.satName);
                    }
                    found = true;
                    break;
                }
            }
            if (!found) {
                BatchInfo bi;
                bi.passIndices.push_back(i);
                bi.uniqueNames.push_back(p.satName);
                batchGroups.push_back({batchStr, bi});
            }
        }
    }

    for (const auto& bg : batchGroups) {
        if (bg.second.uniqueNames.size() >= 8) {
            String commonPrefix = "Constellation";
            if (!bg.second.uniqueNames.empty()) {
                commonPrefix = getCommonPrefix(bg.second.uniqueNames[0]);
                if (commonPrefix.length() < 3) {
                    commonPrefix = "Constellation";
                }
            }

            // Sort passIndices by their aosTime so we process them in temporal order
            std::vector<size_t> sortedIndices = bg.second.passIndices;
            std::sort(sortedIndices.begin(), sortedIndices.end(), [&](size_t a, size_t b) {
                return passes[a].aosTime < passes[b].aosTime;
            });

            for (size_t i = 0; i < sortedIndices.size(); ++i) {
                size_t idx = sortedIndices[i];
                if (passes[idx].eventType < 4) {
                    passes[idx].eventType = 4;
                    if (i < 2) {
                        passes[idx].eventBonus = 2; // Lead passes get +2
                        passes[idx].eventTitle = commonPrefix + " Train (Lead)";
                        passes[idx].eventDesc = "Cluster of newly launched satellites passing in close succession";
                    } else {
                        passes[idx].eventBonus = 1; // Follower passes get +1
                        passes[idx].eventTitle = commonPrefix + " Train";
                        passes[idx].eventDesc = "Follower satellite in the constellation cluster";
                    }
                }
            }
        }
    }

    // 2. CONCURRENT_PASS (同场双星过境)
    for (size_t i = 0; i < passes.size(); ++i) {
        for (size_t j = i + 1; j < passes.size(); ++j) {
            auto& p_i = passes[i];
            auto& p_j = passes[j];
            
            if (p_i.satName == p_j.satName || p_i.maxBrightness > 2.5 || p_j.maxBrightness > 2.5) {
                continue;
            }

            uint32_t overlapStart = std::max(p_i.aosTime, p_j.aosTime);
            uint32_t overlapEnd = std::min(p_i.losTime, p_j.losTime);

            if (overlapEnd > overlapStart) {
                uint32_t overlapDuration = overlapEnd - overlapStart;
                if (overlapDuration >= 90) {
                    if (p_i.eventType < 5) {
                        p_i.eventType = 5;
                        p_i.eventBonus = 2;
                        p_i.eventTitle = "Concurrent Pass";
                        p_i.eventDesc = p_i.satName + " & " + p_j.satName + " visible together for " + String(overlapDuration) + "s";
                    }
                    if (p_j.eventType < 5) {
                        p_j.eventType = 5;
                        p_j.eventBonus = 2;
                        p_j.eventTitle = "Concurrent Pass";
                        p_j.eventDesc = p_i.satName + " & " + p_j.satName + " visible together for " + String(overlapDuration) + "s";
                    }
                }
            }
        }
    }

    // Recalculate and clamp all scores with brightness capping
    for (auto& p : passes) {
        p.score = p.baseScore + p.eventBonus;
        
        // 推荐过境事件中，无光学亮度的事件减去 1 颗星（保底 1 颗星）
        // 业余无线电卫星不受光学可见性影响，不进行无光学亮度惩罚扣星
        if (!p.isRadioPass && (!p.isVisible || p.maxBrightness >= 98.0f)) {
            if (p.score > 1) {
                p.score -= 1;
            }
        }
        
        // Apply brightness capping to suppress dim satellites to high ratings
        if (p.maxBrightness > 4.0 && p.maxBrightness < 98.0f) {
            if (p.score > 2) p.score = 2;
        } else if (p.maxBrightness > 3.0 && p.maxBrightness < 98.0f) {
            if (p.score > 3) p.score = 3;
        } else if (p.maxBrightness > 1.5 && p.maxBrightness < 98.0f) {
            if (p.score > 4) p.score = 4;
        }
        
        if (p.score > 5) p.score = 5;
        if (p.score < 1) p.score = 1;
    }
}
