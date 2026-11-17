#include "space_weather_manager.h"
#include <Preferences.h>
#include <HTTPClient.h>
#include <WiFi.h>

void SpaceWeatherManager::begin() {
    Preferences prefs;
    if (prefs.begin("sp_weather", true)) {
        _kp = prefs.getFloat("kp", 2.0f);
        _lastUpdateTime = prefs.getULong("up_time", 0);
        prefs.end();
    }
    if (_kp < 0.0f) _kp = 0.0f;
    if (_kp > 9.0f) _kp = 9.0f;
}

void SpaceWeatherManager::setKp(float kp) {
    if (kp < 0.0f) kp = 0.0f;
    if (kp > 9.0f) kp = 9.0f;
    _kp = kp;
    _lastUpdateTime = (uint32_t)time(nullptr);
    Preferences prefs;
    if (prefs.begin("sp_weather", false)) {
        prefs.putFloat("kp", _kp);
        prefs.putULong("up_time", _lastUpdateTime);
        prefs.end();
    }
}

const char* SpaceWeatherManager::getStormStatusStr() const {
    if (_kp < 3.0f) return "QUIET";
    if (_kp < 4.0f) return "UNSETTLED";
    if (_kp < 5.0f) return "ACTIVE";
    if (_kp < 6.0f) return "G1-STORM";
    if (_kp < 7.0f) return "G2-STORM";
    return "G3+-STORM";
}

uint16_t SpaceWeatherManager::getStormStatusColor() const {
    // 0x07E0: 绿色, 0xFFE0: 黄色, 0xFD20: 橙色, 0xF800: 红色
    if (_kp < 3.0f) return 0x07E0; // QUIET 绿色
    if (_kp < 4.0f) return 0x07FF; // UNSETTLED 青蓝
    if (_kp < 5.0f) return 0xFFE0; // ACTIVE 黄色
    if (_kp < 6.0f) return 0xFD20; // G1 橙色
    return 0xF800;                 // G2+ 红色警报
}

bool SpaceWeatherManager::syncFromNetwork(WiFiClient* sharedClient) {
    if (WiFi.status() != WL_CONNECTED) {
        return false;
    }

    std::unique_ptr<HTTPClient> http(new HTTPClient());
    if (!http) return false;
    http->setTimeout(3000);
    http->setConnectTimeout(3000);
    http->setUserAgent("Mozilla/5.0 (ESP32-Cardputer; SkyCompass Satellite)");
    http->setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    const char* url = "http://services.swpc.noaa.gov/products/noaa-planetary-k-index.json";
    std::unique_ptr<WiFiClient> localClient;
    if (sharedClient) {
        http->begin(*sharedClient, url);
    } else {
        localClient.reset(new WiFiClient());
        if (!localClient) return false;
        http->begin(*localClient, url);
    }

    int code = http->GET();
    if (code != HTTP_CODE_OK) {
        http->end();
        return false;
    }

    // NOAA 数据是二维数组，结尾类似于：["2026-11-17 00:00:00.000", "2.33", "7", "8"]]
    // 我们仅需流式读取或直接读取并截取最后一段以提取倒数第二项的 Kp 浮点数
    String body = http->getString();
    http->end();

    if (body.length() < 30) return false;

    // 从尾部搜索倒数第二个 '[' 对应的记录项
    int lastBracket = body.lastIndexOf('[');
    if (lastBracket < 0) return false;

    // 在该记录中找各个字段（双引号包裹）
    // 格式：["<time>", "<kp>", "<a_running>", "<stations>"]
    int quote1 = body.indexOf('"', lastBracket);
    if (quote1 < 0) return false;
    int quote2 = body.indexOf('"', quote1 + 1); // time 结束
    if (quote2 < 0) return false;

    int quote3 = body.indexOf('"', quote2 + 1); // kp 开始
    if (quote3 < 0) return false;
    int quote4 = body.indexOf('"', quote3 + 1); // kp 结束
    if (quote4 < 0) return false;

    String kpStr = body.substring(quote3 + 1, quote4);
    float parsedKp = kpStr.toFloat();
    if (parsedKp >= 0.0f && parsedKp <= 9.0f) {
        setKp(parsedKp);
        return true;
    }

    return false;
}
