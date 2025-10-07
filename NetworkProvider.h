#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include "Configuration.h"
#include <curl/curl.h>
#include <stb_image.h>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <memory>

namespace globe
{

// RAII wrapper for CURL handle
class CurlSession
{
private:
    CURL* handle_ = nullptr;

public:
    CurlSession() : handle_(curl_easy_init()) {
        if (!handle_)
        {
            throw std::runtime_error("Failed to initialize CURL");
        }
    }

    ~CurlSession() {
        if (handle_)
        {
            curl_easy_cleanup(handle_);
        }
    }

    // Move only
    CurlSession(CurlSession&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    CurlSession& operator=(CurlSession&& other) noexcept {
        if (this != &other)
        {
            if (handle_) curl_easy_cleanup(handle_);
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    // No copy
    CurlSession(const CurlSession&) = delete;
    CurlSession& operator=(const CurlSession&) = delete;

    CURL* handle() const { return handle_; }

    template<typename T>
    void setOption(CURLoption option, T value) {
        curl_easy_setopt(handle_, option, value);
    }

    CURLcode perform() {
        return curl_easy_perform(handle_);
    }
};

// RAII wrapper for CURL global initialization
class CurlGlobalInit
{
public:
    CurlGlobalInit() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }

    ~CurlGlobalInit() {
        curl_global_cleanup();
    }

    CurlGlobalInit(const CurlGlobalInit&) = delete;
    CurlGlobalInit& operator=(const CurlGlobalInit&) = delete;
};

struct DownloadTask
{
    TileCoord coord;
    std::string url;
    TileCallback callback;
};

class NetworkProvider : public ITileProvider
{
private:
    TileConfig config_;
    std::shared_ptr<ILogger> logger_;

    // Thread pool
    std::vector<std::thread> workers_;
    std::queue<DownloadTask> taskQueue_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCV_;
    std::atomic<bool> running_{ true };

    // Statistics
    std::atomic<int> successCount_{ 0 };
    std::atomic<int> failureCount_{ 0 };

    // CURL global initialization (must be first member for proper init order)
    CurlGlobalInit curlInit_;

    static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
        size_t totalSize = size * nmemb;
        auto* buffer = static_cast<std::vector<unsigned char>*>(userp);
        buffer->insert(buffer->end(),
                       static_cast<unsigned char*>(contents),
                       static_cast<unsigned char*>(contents) + totalSize);
        return totalSize;
    }

    Result<TileData> downloadTile(const std::string& url) {
        CurlSession curl;

        curl.setOption(CURLOPT_URL, url.c_str());
        curl.setOption(CURLOPT_USERAGENT, config_.userAgent.c_str());
        curl.setOption(CURLOPT_TIMEOUT, static_cast<long>(config_.downloadTimeoutSeconds));
        curl.setOption(CURLOPT_FOLLOWLOCATION, 1L);
        curl.setOption(CURLOPT_WRITEFUNCTION, writeCallback);

        std::vector<unsigned char> buffer;
        curl.setOption(CURLOPT_WRITEDATA, &buffer);

        CURLcode res = curl.perform();

        if (res != CURLE_OK)
        {
            return Error(ErrorCode::NetworkError,
                         "CURL error: " + std::string(curl_easy_strerror(res)),
                         url);
        }

        if (buffer.empty())
        {
            return Error(ErrorCode::NetworkError, "Empty response", url);
        }

        // Decode image
        stbi_set_flip_vertically_on_load(true);
        int width, height, channels;
        unsigned char* imgData = stbi_load_from_memory(
            buffer.data(), buffer.size(),
            &width, &height, &channels, 0
        );

        if (!imgData)
        {
            return Error(ErrorCode::ImageDecodeError,
                         "Failed to decode image",
                         url);
        }

        TileData tile;
        tile.width = width;
        tile.height = height;
        tile.channels = channels;
        tile.imageData.assign(imgData, imgData + width * height * channels);

        stbi_image_free(imgData);

        return tile;
    }

    std::string buildUrl(const TileCoord& coord) const {
        std::string url = config_.serverUrl;

        // Replace placeholders
        size_t pos;
        while ((pos = url.find("{z}")) != std::string::npos)
        {
            url.replace(pos, 3, std::to_string(coord.z));
        }
        while ((pos = url.find("{x}")) != std::string::npos)
        {
            url.replace(pos, 3, std::to_string(coord.x));
        }
        while ((pos = url.find("{y}")) != std::string::npos)
        {
            url.replace(pos, 3, std::to_string(coord.y));
        }

        return url;
    }

    void workerThread() {
        while (running_)
        {
            DownloadTask task;
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                queueCV_.wait(lock, [this] {
                    return !taskQueue_.empty() || !running_;
                });

                if (!running_) break;
                if (taskQueue_.empty()) continue;

                task = std::move(taskQueue_.front());
                taskQueue_.pop();
            }

            if (logger_ && running_)
            {
                logger_->debug("Downloading tile: z=" + std::to_string(task.coord.z) +
                               " x=" + std::to_string(task.coord.x) +
                               " y=" + std::to_string(task.coord.y));
            }

            auto result = downloadTile(task.url);

            if (result.isOk())
            {
                successCount_++;
                if (logger_ && running_)
                {
                    logger_->debug("Downloaded tile successfully");
                }
            }
            else
            {
                failureCount_++;
                if (logger_ && running_)
                {
                    logger_->warning("Download failed: " + result.error().message);
                }
            }

            if (task.callback && running_)
            {
                task.callback(task.coord, std::move(result));
            }
        }
    }

public:
    NetworkProvider(const TileConfig& config, std::shared_ptr<ILogger> logger = nullptr)
        : config_(config), logger_(std::move(logger)) {

        if (logger_)
        {
            logger_->info("NetworkProvider initialized with " +
                          std::to_string(config_.downloadThreads) + " threads");
        }

        // Start worker threads
        for (int i = 0; i < config_.downloadThreads; ++i)
        {
            workers_.emplace_back(&NetworkProvider::workerThread, this);
        }
    }

    ~NetworkProvider() override {
        running_ = false;
        queueCV_.notify_all();

        for (auto& worker : workers_)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }

        if (logger_)
        {
            int total = successCount_ + failureCount_;
            if (total > 0)
            {
                float successRate = 100.0f * successCount_ / total;
                logger_->info("NetworkProvider stats - Success: " +
                              std::to_string(successCount_.load()) +
                              ", Failures: " + std::to_string(failureCount_.load()) +
                              " (" + std::to_string(successRate) + "% success rate)");
            }
        }
    }

    Result<TileData> loadTile(const TileCoord& coord) override {
        std::string url = buildUrl(coord);
        return downloadTile(url);
    }

    void loadTileAsync(const TileCoord& coord, TileCallback callback) override {
        if (!running_) return;
        
        std::string url = buildUrl(coord);

        std::lock_guard<std::mutex> lock(queueMutex_);
        taskQueue_.push({ coord, url, std::move(callback) });
        queueCV_.notify_one();
    }

    bool tileExists(const TileCoord& coord) const override {
        // Network provider doesn't know what exists without trying to download
        return true;
    }

    void cancelAll() override {
        std::lock_guard<std::mutex> lock(queueMutex_);
        std::queue<DownloadTask> empty;
        std::swap(taskQueue_, empty);

        if (logger_ && running_)
        {
            logger_->info("Cancelled all pending downloads");
        }
    }

    int getPendingCount() const {
        std::lock_guard<std::mutex> lock(queueMutex_);
        return taskQueue_.size();
    }

    float getSuccessRate() const {
        int total = successCount_ + failureCount_;
        return total > 0 ? (100.0f * successCount_ / total) : 0.0f;
    }
};

} // namespace globe
