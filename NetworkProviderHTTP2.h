#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include "Configuration.h"
#include <curl/curl.h>
#include <stb_image.h>
#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <unordered_map>
#include <vector>
#include <queue>
#include <chrono>

namespace globe
{

// Forward declarations
struct TransferInfo;
class NetworkProviderHTTP2;

// RAII wrapper for CURL multi handle
class CurlMultiSession
{
private:
    CURLM* multi_handle_ = nullptr;

public:
    CurlMultiSession() : multi_handle_(curl_multi_init()) {
        if (!multi_handle_)
        {
            throw std::runtime_error("Failed to initialize CURL multi handle");
        }
    }

    ~CurlMultiSession() {
        if (multi_handle_)
        {
            curl_multi_cleanup(multi_handle_);
        }
    }

    // Move only
    CurlMultiSession(CurlMultiSession&& other) noexcept : multi_handle_(other.multi_handle_) {
        other.multi_handle_ = nullptr;
    }

    CurlMultiSession& operator=(CurlMultiSession&& other) noexcept {
        if (this != &other)
        {
            if (multi_handle_) curl_multi_cleanup(multi_handle_);
            multi_handle_ = other.multi_handle_;
            other.multi_handle_ = nullptr;
        }
        return *this;
    }

    // No copy
    CurlMultiSession(const CurlMultiSession&) = delete;
    CurlMultiSession& operator=(const CurlMultiSession&) = delete;

    CURLM* handle() const { return multi_handle_; }

    CURLMcode addHandle(CURL* easy_handle) {
        return curl_multi_add_handle(multi_handle_, easy_handle);
    }

    CURLMcode removeHandle(CURL* easy_handle) {
        return curl_multi_remove_handle(multi_handle_, easy_handle);
    }

    CURLMcode perform(int* running_handles) {
        return curl_multi_perform(multi_handle_, running_handles);
    }

    CURLMsg* infoRead(int* msgs_in_queue) {
        return curl_multi_info_read(multi_handle_, msgs_in_queue);
    }

    template<typename T>
    void setOption(CURLMoption option, T value) {
        curl_multi_setopt(multi_handle_, option, value);
    }
};

// RAII wrapper for CURL easy handle
class CurlEasyHandle
{
private:
    CURL* handle_ = nullptr;

public:
    CurlEasyHandle() : handle_(curl_easy_init()) {
        if (!handle_)
        {
            throw std::runtime_error("Failed to initialize CURL easy handle");
        }
    }

    ~CurlEasyHandle() {
        if (handle_)
        {
            curl_easy_cleanup(handle_);
        }
    }

    // Move only
    CurlEasyHandle(CurlEasyHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    CurlEasyHandle& operator=(CurlEasyHandle&& other) noexcept {
        if (this != &other)
        {
            if (handle_) curl_easy_cleanup(handle_);
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    // No copy
    CurlEasyHandle(const CurlEasyHandle&) = delete;
    CurlEasyHandle& operator=(const CurlEasyHandle&) = delete;

    CURL* handle() const { return handle_; }
    CURL* release() {
        CURL* h = handle_;
        handle_ = nullptr;
        return h;
    }

    template<typename T>
    void setOption(CURLoption option, T value) {
        curl_easy_setopt(handle_, option, value);
    }
};

// RAII wrapper for CURL global initialization
class CurlGlobalInitHTTP2
{
public:
    CurlGlobalInitHTTP2() {
        curl_global_init(CURL_GLOBAL_ALL);
    }

    ~CurlGlobalInitHTTP2() {
        curl_global_cleanup();
    }

    CurlGlobalInitHTTP2(const CurlGlobalInitHTTP2&) = delete;
    CurlGlobalInitHTTP2& operator=(const CurlGlobalInitHTTP2&) = delete;
};

// Structure to track individual transfer
struct TransferInfo
{
    TileCoord coord;
    std::string url;
    TileCallback callback;
    std::vector<unsigned char> buffer;
    CURL* easy_handle = nullptr;
    std::chrono::steady_clock::time_point start_time;

    TransferInfo(const TileCoord& c, const std::string& u, TileCallback cb)
        : coord(c), url(u), callback(std::move(cb)),
          start_time(std::chrono::steady_clock::now()) {}
};

// Download request for queue
struct DownloadRequest
{
    TileCoord coord;
    TileCallback callback;
};

// Performance statistics
struct NetworkStats
{
    std::atomic<uint64_t> totalDownloads{ 0 };
    std::atomic<uint64_t> successfulDownloads{ 0 };
    std::atomic<uint64_t> failedDownloads{ 0 };
    std::atomic<uint64_t> totalBytesDownloaded{ 0 };
    std::atomic<uint64_t> totalDownloadTimeMs{ 0 };
    std::atomic<uint32_t> http2Connections{ 0 };
    std::atomic<uint32_t> http1Connections{ 0 };

    void reset() {
        totalDownloads = 0;
        successfulDownloads = 0;
        failedDownloads = 0;
        totalBytesDownloaded = 0;
        totalDownloadTimeMs = 0;
        http2Connections = 0;
        http1Connections = 0;
    }

    float getSuccessRate() const {
        uint64_t total = totalDownloads.load();
        return total > 0 ? (100.0f * successfulDownloads.load() / total) : 0.0f;
    }

    float getAverageSpeedKBps() const {
        uint64_t timeMs = totalDownloadTimeMs.load();
        if (timeMs == 0) return 0.0f;
        return (totalBytesDownloaded.load() / 1024.0f) / (timeMs / 1000.0f);
    }

    float getHTTP2Percentage() const {
        uint32_t total = http2Connections.load() + http1Connections.load();
        return total > 0 ? (100.0f * http2Connections.load() / total) : 0.0f;
    }
};

class NetworkProviderHTTP2 : public ITileProvider
{
private:
    TileConfig config_;
    std::shared_ptr<ILogger> logger_;

    // CURL global initialization (must be first member for proper init order)
    CurlGlobalInitHTTP2 curlInit_;

    // Multi handle for async operations
    CurlMultiSession multiHandle_;

    // Active transfers
    std::unordered_map<CURL*, std::unique_ptr<TransferInfo>> activeTransfers_;
    mutable std::mutex transfersMutex_;

    // Request queue
    std::queue<DownloadRequest> requestQueue_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCV_;

    // Connection pool for reuse
    std::vector<CURL*> connectionPool_;
    mutable std::mutex poolMutex_;

    // Worker thread
    std::thread workerThread_;
    std::atomic<bool> running_{ true };

    // Statistics
    NetworkStats stats_;

    // Configuration
    static constexpr int MAX_CONCURRENT_TRANSFERS = 20;
    static constexpr int MAX_HOST_CONNECTIONS = 6;
    static constexpr int CONNECTION_POOL_SIZE = 10;

    // Callbacks
    static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
        size_t totalSize = size * nmemb;
        auto* buffer = static_cast<std::vector<unsigned char>*>(userp);
        buffer->insert(buffer->end(),
                       static_cast<unsigned char*>(contents),
                       static_cast<unsigned char*>(contents) + totalSize);
        return totalSize;
    }

    // Get or create an easy handle from the pool
    CURL* getEasyHandle() {
        std::lock_guard<std::mutex> lock(poolMutex_);

        if (!connectionPool_.empty())
        {
            CURL* handle = connectionPool_.back();
            connectionPool_.pop_back();
            curl_easy_reset(handle);
            return handle;
        }

        // Create new handle if pool is empty
        return curl_easy_init();
    }

    // Return handle to pool
    void returnEasyHandle(CURL* handle) {
        if (!handle) return;

        std::lock_guard<std::mutex> lock(poolMutex_);

        if (connectionPool_.size() < CONNECTION_POOL_SIZE)
        {
            curl_easy_reset(handle);
            connectionPool_.push_back(handle);
        }
        else
        {
            curl_easy_cleanup(handle);
        }
    }

    // Configure easy handle for HTTP/2
    void configureEasyHandle(CURL* handle, TransferInfo* info) {
        curl_easy_setopt(handle, CURLOPT_URL, info->url.c_str());
        curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, writeCallback);
        curl_easy_setopt(handle, CURLOPT_WRITEDATA, &info->buffer);
        curl_easy_setopt(handle, CURLOPT_PRIVATE, info);
        curl_easy_setopt(handle, CURLOPT_USERAGENT, config_.userAgent.c_str());
        curl_easy_setopt(handle, CURLOPT_TIMEOUT, static_cast<long>(config_.downloadTimeoutSeconds));
        curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 5L);

        // Enable HTTP/2 support (will fallback to HTTP/1.1 if server doesn't support it)
        curl_easy_setopt(handle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2_0);

        // Connection reuse and pipelining
        curl_easy_setopt(handle, CURLOPT_FRESH_CONNECT, 0L);
        curl_easy_setopt(handle, CURLOPT_FORBID_REUSE, 0L);

        // Enable TCP keep-alive
        curl_easy_setopt(handle, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(handle, CURLOPT_TCP_KEEPIDLE, 120L);
        curl_easy_setopt(handle, CURLOPT_TCP_KEEPINTVL, 60L);

        // SSL/TLS options for better performance
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(handle, CURLOPT_SSL_SESSIONID_CACHE, 1L);

        // Enable compression
        curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    }

    // Build URL from tile coordinates
    std::string buildUrl(const TileCoord& coord) const {
        std::string url = config_.serverUrl;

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

    // Process a completed transfer
    void processCompletedTransfer(TransferInfo* info, CURLcode result) {
        auto duration = std::chrono::steady_clock::now() - info->start_time;
        auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();

        stats_.totalDownloads++;
        stats_.totalDownloadTimeMs += durationMs;

        // Get HTTP version used
        long httpVersion = 0;
        curl_easy_getinfo(info->easy_handle, CURLINFO_HTTP_VERSION, &httpVersion);

        if (httpVersion == CURL_HTTP_VERSION_2_0)
        {
            stats_.http2Connections++;
        }
        else
        {
            stats_.http1Connections++;
        }

        // Initialize with error result - will be replaced with success if download succeeds
        Result<TileData> tileResult = Error(ErrorCode::NetworkError,
                                             "Unknown error",
                                             info->url);

        if (result == CURLE_OK)
        {
            long httpCode = 0;
            curl_easy_getinfo(info->easy_handle, CURLINFO_RESPONSE_CODE, &httpCode);

            if (httpCode == 200 && !info->buffer.empty())
            {
                stats_.totalBytesDownloaded += info->buffer.size();

                // Decode image
                stbi_set_flip_vertically_on_load(true);
                int width, height, channels;
                unsigned char* imgData = stbi_load_from_memory(
                    info->buffer.data(),
                    static_cast<int>(info->buffer.size()),
                    &width, &height, &channels, 0
                );

                if (imgData)
                {
                    TileData tile;
                    tile.width = width;
                    tile.height = height;
                    tile.channels = channels;
                    tile.imageData.assign(imgData, imgData + width * height * channels);
                    stbi_image_free(imgData);

                    stats_.successfulDownloads++;
                    tileResult = tile;

                    if (logger_)
                    {
                        std::string proto = (httpVersion == CURL_HTTP_VERSION_2_0) ? "HTTP/2" : "HTTP/1.1";
                        logger_->debug("Downloaded tile z=" + std::to_string(info->coord.z) +
                                       " x=" + std::to_string(info->coord.x) +
                                       " y=" + std::to_string(info->coord.y) +
                                       " (" + proto + ", " + std::to_string(durationMs) + "ms, " +
                                       std::to_string(info->buffer.size() / 1024) + "KB)");
                    }
                }
                else
                {
                    stats_.failedDownloads++;
                    tileResult = Error(ErrorCode::ImageDecodeError,
                                       "Failed to decode image",
                                       info->url);

                    if (logger_)
                    {
                        logger_->warning("Failed to decode tile: " + info->url);
                    }
                }
            }
            else
            {
                stats_.failedDownloads++;
                tileResult = Error(ErrorCode::NetworkError,
                                   "HTTP error code: " + std::to_string(httpCode),
                                   info->url);

                if (logger_)
                {
                    logger_->warning("HTTP error " + std::to_string(httpCode) + " for: " + info->url);
                }
            }
        }
        else
        {
            stats_.failedDownloads++;
            tileResult = Error(ErrorCode::NetworkError,
                               "CURL error: " + std::string(curl_easy_strerror(result)),
                               info->url);

            if (logger_)
            {
                logger_->warning("Download failed: " + std::string(curl_easy_strerror(result)));
            }
        }

        // Call callback
        if (info->callback && running_)
        {
            info->callback(info->coord, std::move(tileResult));
        }
    }

    // Main worker thread function
    void workerThreadFunc() {
        while (running_)
        {
            // Process pending requests and add to multi handle
            {
                std::unique_lock<std::mutex> queueLock(queueMutex_);
                std::unique_lock<std::mutex> transfersLock(transfersMutex_);

                // Add new transfers up to the limit
                while (!requestQueue_.empty() &&
                       activeTransfers_.size() < MAX_CONCURRENT_TRANSFERS)
                {
                    DownloadRequest request = std::move(requestQueue_.front());
                    requestQueue_.pop();

                    // Create transfer info
                    std::string url = buildUrl(request.coord);
                    auto info = std::make_unique<TransferInfo>(
                        request.coord, url, std::move(request.callback)
                    );

                    // Get handle and configure
                    CURL* easyHandle = getEasyHandle();
                    info->easy_handle = easyHandle;
                    configureEasyHandle(easyHandle, info.get());

                    // Add to multi handle
                    CURLMcode mc = multiHandle_.addHandle(easyHandle);
                    if (mc == CURLM_OK)
                    {
                        activeTransfers_[easyHandle] = std::move(info);
                    }
                    else
                    {
                        if (logger_)
                        {
                            logger_->error("Failed to add handle to multi: " +
                                           std::string(curl_multi_strerror(mc)));
                        }
                        returnEasyHandle(easyHandle);
                    }
                }
            }

            // Perform multi handle operations
            int runningHandles = 0;
            CURLMcode mc = multiHandle_.perform(&runningHandles);

            if (mc != CURLM_OK)
            {
                if (logger_)
                {
                    logger_->error("Multi perform error: " +
                                   std::string(curl_multi_strerror(mc)));
                }
            }

            // Check for completed transfers
            int msgsLeft = 0;
            while (CURLMsg* msg = multiHandle_.infoRead(&msgsLeft))
            {
                if (msg->msg == CURLMSG_DONE)
                {
                    CURL* easyHandle = msg->easy_handle;
                    CURLcode result = msg->data.result;

                    std::unique_lock<std::mutex> transfersLock(transfersMutex_);
                    auto it = activeTransfers_.find(easyHandle);
                    if (it != activeTransfers_.end())
                    {
                        TransferInfo* info = it->second.get();
                        processCompletedTransfer(info, result);

                        // Remove from multi handle and return to pool
                        multiHandle_.removeHandle(easyHandle);
                        returnEasyHandle(easyHandle);

                        // Remove from active transfers
                        activeTransfers_.erase(it);
                    }
                }
            }

            // Wait a bit if no active transfers
            if (runningHandles == 0)
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                queueCV_.wait_for(lock, std::chrono::milliseconds(10), [this] {
                    return !requestQueue_.empty() || !running_;
                });
            }
            else
            {
                // Small sleep to avoid busy-waiting
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

public:
    NetworkProviderHTTP2(const TileConfig& config, std::shared_ptr<ILogger> logger = nullptr)
        : config_(config), logger_(std::move(logger)) {

        // Configure multi handle for optimal performance
        multiHandle_.setOption(CURLMOPT_MAXCONNECTS, static_cast<long>(CONNECTION_POOL_SIZE));
        multiHandle_.setOption(CURLMOPT_MAX_HOST_CONNECTIONS, static_cast<long>(MAX_HOST_CONNECTIONS));
        multiHandle_.setOption(CURLMOPT_MAX_TOTAL_CONNECTIONS, static_cast<long>(MAX_CONCURRENT_TRANSFERS));

        // Enable HTTP/2 multiplexing
        multiHandle_.setOption(CURLMOPT_PIPELINING, CURLPIPE_MULTIPLEX);

        if (logger_)
        {
            logger_->info("NetworkProviderHTTP2 initialized with HTTP/2 support");
            logger_->info("Max concurrent transfers: " + std::to_string(MAX_CONCURRENT_TRANSFERS));
            logger_->info("Max connections per host: " + std::to_string(MAX_HOST_CONNECTIONS));
        }

        // Start worker thread
        workerThread_ = std::thread(&NetworkProviderHTTP2::workerThreadFunc, this);
    }

    ~NetworkProviderHTTP2() override {
        running_ = false;
        queueCV_.notify_all();

        if (workerThread_.joinable())
        {
            workerThread_.join();
        }

        // Clean up active transfers
        {
            std::lock_guard<std::mutex> lock(transfersMutex_);
            for (auto& pair : activeTransfers_)
            {
                multiHandle_.removeHandle(pair.first);
                returnEasyHandle(pair.first);
            }
            activeTransfers_.clear();
        }

        // Clean up connection pool
        {
            std::lock_guard<std::mutex> lock(poolMutex_);
            for (CURL* handle : connectionPool_)
            {
                curl_easy_cleanup(handle);
            }
            connectionPool_.clear();
        }

        if (logger_)
        {
            logger_->info("NetworkProviderHTTP2 statistics:");
            logger_->info("  Total downloads: " + std::to_string(stats_.totalDownloads.load()));
            logger_->info("  Successful: " + std::to_string(stats_.successfulDownloads.load()));
            logger_->info("  Failed: " + std::to_string(stats_.failedDownloads.load()));
            logger_->info("  Success rate: " + std::to_string(stats_.getSuccessRate()) + "%");
            logger_->info("  HTTP/2 usage: " + std::to_string(stats_.getHTTP2Percentage()) + "%");
            logger_->info("  Average speed: " + std::to_string(stats_.getAverageSpeedKBps()) + " KB/s");
            logger_->info("  Total data: " + std::to_string(stats_.totalBytesDownloaded.load() / 1024 / 1024) + " MB");
        }
    }

    Result<TileData> loadTile(const TileCoord& coord) override {
        // For synchronous loading, we'll use a simple approach
        std::string url = buildUrl(coord);

        CurlEasyHandle curl;
        std::vector<unsigned char> buffer;

        curl.setOption(CURLOPT_URL, url.c_str());
        curl.setOption(CURLOPT_WRITEFUNCTION, writeCallback);
        curl.setOption(CURLOPT_WRITEDATA, &buffer);
        curl.setOption(CURLOPT_USERAGENT, config_.userAgent.c_str());
        curl.setOption(CURLOPT_TIMEOUT, static_cast<long>(config_.downloadTimeoutSeconds));
        curl.setOption(CURLOPT_FOLLOWLOCATION, 1L);
        curl.setOption(CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2_0);

        CURLcode res = curl_easy_perform(curl.handle());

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
            buffer.data(), static_cast<int>(buffer.size()),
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

    void loadTileAsync(const TileCoord& coord, TileCallback callback) override {
        if (!running_) return;

        std::lock_guard<std::mutex> lock(queueMutex_);
        requestQueue_.push({ coord, std::move(callback) });
        queueCV_.notify_one();
    }

    bool tileExists(const TileCoord& coord) const override {
        // Network provider doesn't know what exists without trying to download
        return true;
    }

    void cancelAll() override {
        std::lock_guard<std::mutex> lock(queueMutex_);
        std::queue<DownloadRequest> empty;
        std::swap(requestQueue_, empty);

        if (logger_)
        {
            logger_->info("Cancelled all pending downloads");
        }
    }

    int getPendingCount() const {
        std::lock_guard<std::mutex> lock(queueMutex_);
        return static_cast<int>(requestQueue_.size());
    }

    int getActiveCount() const {
        std::lock_guard<std::mutex> lock(transfersMutex_);
        return static_cast<int>(activeTransfers_.size());
    }

    const NetworkStats& getStats() const {
        return stats_;
    }

    void resetStats() {
        stats_.reset();
    }

    float getSuccessRate() const {
        return stats_.getSuccessRate();
    }
};

} // namespace globe
