#pragma once

#include "Result.h"
#include "ILogger.h"
#include <curl/curl.h>
#include <string>
#include <regex>
#include <memory>

namespace globe {

class WMTSCapabilities {
private:
    static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
        size_t totalSize = size * nmemb;
        auto* buffer = static_cast<std::string*>(userp);
        buffer->append(static_cast<char*>(contents), totalSize);
        return totalSize;
    }

public:
    static Result<int> getMaxZoomLevel(const std::string& capabilitiesUrl,
                                       const std::string& userAgent = "WMTS-Globe-Renderer/2.0",
                                       int timeoutSeconds = 10,
                                       std::shared_ptr<ILogger> logger = nullptr) {

        if (logger) {
            logger->info("Fetching WMTS capabilities from: " + capabilitiesUrl);
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            return Error(ErrorCode::NetworkError, "Failed to initialize CURL");
        }

        std::string response;
        curl_easy_setopt(curl, CURLOPT_URL, capabilitiesUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent.c_str());
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeoutSeconds));
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

        CURLcode res = curl_easy_perform(curl);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            return Error(ErrorCode::NetworkError,
                        "Failed to fetch capabilities: " + std::string(curl_easy_strerror(res)));
        }

        // Parse XML to find maximum TileMatrix identifier
        // Look for patterns like: <ows:Identifier>18</ows:Identifier> inside TileMatrix elements
        std::regex tileMatrixRegex(R"(<TileMatrix>[\s\S]*?<ows:Identifier>(\d+)</ows:Identifier>)");
        std::sregex_iterator iter(response.begin(), response.end(), tileMatrixRegex);
        std::sregex_iterator end;

        int maxZoom = -1;
        while (iter != end) {
            int zoom = std::stoi((*iter)[1].str());
            if (zoom > maxZoom) {
                maxZoom = zoom;
            }
            ++iter;
        }

        if (maxZoom < 0) {
            return Error(ErrorCode::NetworkError, "Could not parse max zoom level from capabilities");
        }

        if (logger) {
            logger->info("Detected max zoom level: " + std::to_string(maxZoom));
        }

        return maxZoom;
    }
};

} // namespace globe
