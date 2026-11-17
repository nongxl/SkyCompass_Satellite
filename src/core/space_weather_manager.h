#ifndef SPACE_WEATHER_MANAGER_H
#define SPACE_WEATHER_MANAGER_H

#include <Arduino.h>
#include <WiFiClient.h>

class SpaceWeatherManager {
public:
    static SpaceWeatherManager& getInstance() {
        static SpaceWeatherManager instance;
        return instance;
    }

    void begin();
    float getKp() const { return _kp; }
    void setKp(float kp);
    bool isStorm() const { return _kp >= 5.0f; }
    const char* getStormStatusStr() const;
    uint16_t getStormStatusColor() const;

    // 网络同步 Kp 指数 (在 WiFi 连通时调用，超时快速返回，失败保持缓存)
    bool syncFromNetwork(WiFiClient* sharedClient = nullptr);

private:
    SpaceWeatherManager() = default;
    float _kp = 2.0f;
    uint32_t _lastUpdateTime = 0;
};

#endif // SPACE_WEATHER_MANAGER_H
