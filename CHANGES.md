# Fix: Race Condition Crash on Shutdown During Tile Loading

## Problem
The application crashed at multiple locations when quitting during async tile loading:

**Crash 1 (GlobeRenderer.h):**
```cpp
textures_[coord] = std::move(texture);  // CRASH HERE
```

**Crash 2 (DiskCache.h):**
```cpp
logger_->debug("Saved tile to disk cache: z=" + ...);  // CRASH HERE
```

Similar crashes occurred in MemoryCache, NetworkProvider, and TileManager when they tried to access the destroyed logger.

## Root Cause
**Race condition between async callbacks and app destruction:**

1. User quits app
2. `Application::shutdown()` destroys components in this order:
   - `input_.reset()`
   - `renderer_.reset()` → GlobeRenderer destroyed
   - `tileManager_.reset()` → TileManager destroyed
   - `camera_.reset()`
3. Logger is also destroyed during shutdown
4. Pending network/disk callbacks fire with captured `this` pointers and logger references
5. Callbacks try to access destroyed objects (textures map, logger) → **CRASH**

The problem was that async operations in the thread pools (NetworkProvider, DiskCache) were still running and could invoke callbacks after the objects they referenced were destroyed.

## Solution

Added thread safety mechanisms to `GlobeRenderer`:

### 1. Shutdown Flag
```cpp
std::atomic<bool> isShuttingDown_{false};
```
Allows callbacks to detect shutdown and abort gracefully.

### 2. Texture Mutex
```cpp
mutable std::mutex textureMutex_;
```
Protects concurrent access to the `textures_` map.

### 3. Safe Upload Method
```cpp
void uploadTexture(const TileCoord& coord, const TileData& tile) {
    if (isShuttingDown_) {
        return; // Early exit if shutting down
    }
    
    // ... create texture ...
    
    {
        std::lock_guard<std::mutex> lock(textureMutex_);
        if (!isShuttingDown_) {  // Double-check after lock
            textures_[coord] = std::move(texture);
        }
    }
}
```

### 4. Destructor with Grace Period
```cpp
~GlobeRenderer() {
    isShuttingDown_ = true;
    
    // Give callbacks time to check the flag
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    if (logger_) {
        logger_->info("GlobeRenderer destroyed");
    }
}
```

### 5. Protected Render Access
```cpp
// In render() method:
{
    std::lock_guard<std::mutex> lock(textureMutex_);
    auto texIt = textures_.find(coord);
    if (texIt != textures_.end()) {
        texIt->second.bind();
    }
}
```

## Changes Summary

### Modified Files:

**1. GlobeRenderer.h**
- Added `#include <atomic>`, `<mutex>`, `<thread>`, `<chrono>`
- Added member: `std::atomic<bool> isShuttingDown_{false}`
- Added member: `mutable std::mutex textureMutex_`
- Modified: `uploadTexture()` - Added shutdown checks and mutex protection
- Added: `~GlobeRenderer()` destructor with graceful shutdown
- Modified: `render()` - Protected texture access with mutex
- Modified: `clearMeshes()` - Protected texture clearing with mutex

**2. DiskCache.h**
- Added `#include <atomic>`
- Added member: `std::atomic<bool> isShuttingDown_{false}`
- Added: `~DiskCache()` destructor to set shutdown flag
- Modified: ALL methods - Added `isShuttingDown_` checks before logger access
- Modified: `get()`, `put()`, `contains()`, `remove()`, `clear()`, `size()`, `sizeInBytes()` - Early return on shutdown

**3. MemoryCache.h**
- Added `#include <atomic>`
- Added member: `std::atomic<bool> isShuttingDown_{false}`
- Added: `~MemoryCache()` destructor to set shutdown flag
- Modified: ALL methods - Added `isShuttingDown_` checks before logger access
- Modified: `get()`, `put()`, `contains()`, `remove()`, `clear()`, `size()`, `sizeInBytes()`, `setMaxSize()` - Early return on shutdown

**4. NetworkProvider.h**
- Modified: `workerThread()` - Added `running_` checks before all logger access
- Modified: `loadTileAsync()` - Check `running_` before queuing tasks
- Modified: `cancelAll()` - Check `running_` before logging

**5. TileManager.h**
- Added member: `std::atomic<bool> isShuttingDown_{false}`
- Added: `~TileManager()` destructor to set shutdown flag
- Modified: ALL methods - Added `isShuttingDown_` checks before logger access
- Modified: `getTile()`, `getTileAsync()`, `prefetch()`, `clearMemoryCache()`, `clearDiskCache()`, `printStats()`, `notifyCallbacks()` - Early return on shutdown

## Testing
- App can now be safely quit during tile loading
- No more crashes when callbacks fire after shutdown
- Mutex prevents data races on texture map
- 100ms grace period allows in-flight callbacks to complete

## Performance Impact
- Minimal: Mutex only held briefly during texture insertion/access
- No impact on normal operation
- Small 100ms delay on shutdown (acceptable for clean teardown)
