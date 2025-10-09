// osm_globe_async_glad.cpp
// Async OpenStreetMap globe demo using GLAD + GLM + libcurl + stb_image
// Persistent PBO DMA uploads, no blocking GL calls.

//#include <glad/glad.h>
//#include <GLFW/glfw3.h>
//#include <glm/glm.hpp>
//#include <glm/gtc/matrix_transform.hpp>
//#include <glm/gtc/type_ptr.hpp>
//
////#define STB_IMAGE_IMPLEMENTATION
//#include <stb_image.h>
//
//#include <curl/curl.h>
//#include <atomic>
//#include <thread>
//#include <mutex>
//#include <condition_variable>
//#include <queue>
//#include <unordered_map>
//#include <unordered_set>
//#include <iostream>
//#include <sstream>
//#include <vector>
//
//#define _USE_MATH_DEFINES
//#include <math.h>
//#include <chrono>
//#include <cstring>
//
//#undef min;
//#undef max;
//
//#include <algorithm>
//
//
//
//// ================= CONFIG =================
//constexpr int TILE_PX = 256;
//constexpr int TILE_BYTES = TILE_PX * TILE_PX * 4;
//constexpr int MAX_ZOOM = 5;
//constexpr int MIN_ZOOM = 0;
//constexpr int START_ZOOM = 3;
//constexpr int REQUEST_RADIUS = 6;
//constexpr int DOWNLOAD_THREADS = 4;
//constexpr int FRAME_UPLOAD_BUDGET = 128;
//constexpr int ATLAS_SIZE = 16384;
//constexpr bool TRY_SPARSE = true;
//
//constexpr const char* OSM_CONTACT = "robert_delafond@free.fr";
//constexpr const char* OSM_UA = "AsyncGlobeGLAD/1.0";
//
//// ============= Tile types ==============
//struct TileKey
//{
//    int z, x, y;
//    bool operator==(const TileKey& o) const noexcept { return z == o.z && x == o.x && y == o.y; }
//};
//struct TileHash
//{
//    std::size_t operator()(const TileKey& k) const noexcept {
//        return (k.z * 73856093) ^ (k.x * 19349663) ^ (k.y * 83492791);
//    }
//};
//struct TilePacket
//{
//    TileKey key;
//    std::vector<unsigned char> rgba;
//};
//
//// ============= Thread-safe queues =============
//class TileQueue
//{
//    std::mutex m;
//    std::condition_variable cv;
//    std::queue<TilePacket> q;
//public:
//    void push(TilePacket&& p){ { std::lock_guard<std::mutex> lk(m); q.push(std::move(p)); } cv.notify_one(); }
//    bool try_pop(TilePacket& out){
//        std::lock_guard<std::mutex> lk(m);
//        if (q.empty()) return false;
//        out = std::move(q.front()); q.pop(); return true;
//    }
//};
//static TileQueue gDecodedTiles;
//static std::atomic<bool> gQuit{ false };
//
//// ============= HTTP (libcurl) =============
//size_t writeCB(char* ptr, size_t size, size_t nmemb, void* userdata) {
//    auto* buf = reinterpret_cast<std::vector<unsigned char>*>(userdata);
//    buf->insert(buf->end(), ptr, ptr + size * nmemb);
//    return size * nmemb;
//}
//std::string tileURL(const TileKey& k) {
//    std::ostringstream ss;
//    ss << "https://tile.openstreetmap.org/" << k.z << "/" << k.x << "/" << k.y << ".png";
//    return ss.str();
//}
//std::string makeUA() {
//    std::ostringstream ss;
//    ss << OSM_UA << " (+mailto:" << OSM_CONTACT << ")";
//    return ss.str();
//}
//
//struct DownloadTask { TileKey key; };
//class DownloadQueue
//{
//    std::mutex m;
//    std::condition_variable cv;
//    std::queue<DownloadTask> q;
//public:
//    void push(DownloadTask&& t){ { std::lock_guard<std::mutex> lk(m); q.push(std::move(t)); } cv.notify_one(); }
//    bool wait_pop(DownloadTask& out){
//        std::unique_lock<std::mutex> lk(m);
//        cv.wait(lk, [&]{return !q.empty() || gQuit.load(); });
//        if (q.empty()) return false;
//        out = q.front(); q.pop(); return true;
//    }
//} gDownloadQueue;
//
//static std::mutex gInflightMut;
//static std::unordered_set<TileKey, TileHash> gInflight;
//
//void downloadWorker() {
//    CURL* curl = curl_easy_init();
//    if (!curl) return;
//    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
//    curl_easy_setopt(curl, CURLOPT_USERAGENT, makeUA().c_str());
//    while (!gQuit)
//    {
//        DownloadTask task;
//        if (!gDownloadQueue.wait_pop(task)) continue;
//        std::vector<unsigned char> data;
//        curl_easy_setopt(curl, CURLOPT_URL, tileURL(task.key).c_str());
//        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &data);
//        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCB);
//
//
//        CURLcode res = curl_easy_perform(curl);
//        if (res != CURLE_OK)
//        {
//            fprintf(stderr, "curl fail: %s\n", curl_easy_strerror(res));
//
//            int w, h, ch;
//            unsigned char* img = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &ch, 4);
//            if (img && w == TILE_PX && h == TILE_PX)
//            {
//                TilePacket pkt;
//                pkt.key = task.key;
//                pkt.rgba.assign(img, img + TILE_BYTES);
//                gDecodedTiles.push(std::move(pkt));
//            }
//            if (img) stbi_image_free(img);
//        }
//        else
//        {
//            long code = 0;
//            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
//            fprintf(stderr, "HTTP %ld for z=%d x=%d y=%d\n",
//                    code, task.key.z, task.key.x, task.key.y);
//        }
//
//        std::lock_guard<std::mutex> lk(gInflightMut);
//        gInflight.erase(task.key);
//    }
//    curl_easy_cleanup(curl);
//}
//
//// ============= PBO and texture =============
//struct PBOStream
//{
//    GLuint pbo = 0; GLubyte* base = nullptr;
//    GLsizeiptr size = 0; GLintptr head = 0, tail = 0;
//    std::deque<GLsync> fences;
//};
//struct MegaTexture { GLuint id = 0; bool sparse = false; int size = ATLAS_SIZE; };
//
//void initPBO(PBOStream& s) {
//    s.size = 2048 * TILE_BYTES;
//    glCreateBuffers(1, &s.pbo);
//    glNamedBufferStorage(s.pbo, s.size, nullptr,
//                         GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
//    s.base = (GLubyte*)glMapNamedBufferRange(s.pbo, 0, s.size,
//                                             GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
//}
//void retireFences(PBOStream& s) {
//    while (!s.fences.empty())
//    {
//        GLsync f = s.fences.front();
//        if (glClientWaitSync(f, 0, 0) == GL_ALREADY_SIGNALED)
//        {
//            glDeleteSync(f);
//            s.fences.pop_front();
//            s.tail = (s.tail + TILE_BYTES) % s.size;
//        }
//        else break;
//    }
//}
//bool ringAlloc(PBOStream& s, GLintptr& off) {
//    GLintptr next = (s.head + TILE_BYTES) % s.size;
//    if (next == s.tail) { retireFences(s); next = (s.head + TILE_BYTES) % s.size; if (next == s.tail) return false; }
//    off = s.head; s.head = next; return true;
//}
//
//MegaTexture createMegaTexture() {
//    MegaTexture m;
//    GLint maxSize; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
//    m.size = std::min(ATLAS_SIZE, maxSize);
//    m.sparse = TRY_SPARSE && glfwExtensionSupported("GL_ARB_sparse_texture");
//    glCreateTextures(GL_TEXTURE_2D, 1, &m.id);
//    glTextureStorage2D(m.id, 8, GL_RGBA8, m.size, m.size);
//    glTextureParameteri(m.id, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
//    glTextureParameteri(m.id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
//    return m;
//}
//
//// simple atlas coords (wrap around)
//void atlasCoords(const TileKey& k, int& ax, int& ay) {
//    int N = 1 << k.z;
//    int maxTiles = std::min(N, ATLAS_SIZE / TILE_PX);
//    ax = (k.x % maxTiles) * TILE_PX;
//    ay = (k.y % maxTiles) * TILE_PX;
//}
//namespace m { template<class T> T min(T a, T b){ return a < b ? a : b; } }
//
//void uploadTile(const MegaTexture& tex, PBOStream& pbo, const TilePacket& t){
//    GLintptr off; if (!ringAlloc(pbo, off)) return;
//    std::memcpy(pbo.base + off, t.rgba.data(), TILE_BYTES);
//    int ax, ay; atlasCoords(t.key, ax, ay);
//    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo.pbo);
//    glTextureSubImage2D(tex.id, 0, ax, ay, TILE_PX, TILE_PX, GL_RGBA, GL_UNSIGNED_BYTE, (void*)off);
//    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
//    pbo.fences.push_back(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0));
//}
//
//// ============= Globe Mesh =============
//struct Mesh { GLuint vao = 0, vbo = 0, ebo = 0; GLsizei count = 0; };
//Mesh makeSphere(int stacks = 64, int slices = 128) {
//    std::vector<float> v;
//    std::vector<unsigned> idx;
//    for (int i = 0; i <= stacks; ++i)
//    {
//        float t = float(i) / stacks;
//        float phi = t * M_PI - M_PI / 2.f;
//        float cp = cosf(phi), sp = sinf(phi);
//        for (int j = 0; j <= slices; ++j)
//        {
//            float s = float(j) / slices;
//            float th = s * 2.f * M_PI;
//            float ct = cosf(th), st = sinf(th);
//            float x = cp * ct, y = sp, z = cp * st;
//
//            // ✅ Fixed — no narrowing conversion
//            v.push_back(x); v.push_back(y); v.push_back(z);
//            v.push_back(x); v.push_back(y); v.push_back(z);
//        }
//    }
//    for (int i = 0; i < stacks; ++i)
//        for (int j = 0; j < slices; ++j)
//        {
//            int a = i * (slices + 1) + j;
//            int b = a + slices + 1;
//            idx.insert(idx.end(), { (unsigned)a, (unsigned)b, (unsigned)(a + 1),
//                                    (unsigned)(a + 1), (unsigned)b, (unsigned)(b + 1) });
//        }
//
//    Mesh m;
//    glCreateVertexArrays(1, &m.vao);
//    glCreateBuffers(1, &m.vbo);
//    glNamedBufferStorage(m.vbo, v.size() * sizeof(float), v.data(), 0);
//    glCreateBuffers(1, &m.ebo);
//    glNamedBufferStorage(m.ebo, idx.size() * sizeof(unsigned), idx.data(), 0);
//    glVertexArrayVertexBuffer(m.vao, 0, m.vbo, 0, 6 * sizeof(float));
//    glEnableVertexArrayAttrib(m.vao, 0);
//    glVertexArrayAttribFormat(m.vao, 0, 3, GL_FLOAT, GL_FALSE, 0);
//    glEnableVertexArrayAttrib(m.vao, 1);
//    glVertexArrayAttribFormat(m.vao, 1, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float));
//    glVertexArrayAttribBinding(m.vao, 0, 0);
//    glVertexArrayAttribBinding(m.vao, 1, 0);
//    glVertexArrayElementBuffer(m.vao, m.ebo);
//    m.count = static_cast<GLsizei>(idx.size());
//    return m;
//}
//
//// ============= Shader =============
//const char* vsSrc = R"(#version 450
//layout(location=0) in vec3 aPos;layout(location=1) in vec3 aNrm;
//uniform mat4 uMVP;out vec3 vPos;
//void main(){vPos=aPos;gl_Position=uMVP*vec4(aPos,1);})";
//const char* fsSrc = R"(#version 450
//in vec3 vPos;out vec4 FragColor;uniform sampler2D uTex;
//void main(){
// vec3 n=normalize(vPos);
// float lon=atan(n.z,n.x),lat=asin(clamp(n.y,-1,1));
// float u=(lon+3.14159265)/(2*3.14159265);
// float s=tan(3.14159265/4+lat/2);
// float v=0.5-log(max(s,1e-6))/(2*3.14159265);
// FragColor=texture(uTex,vec2(u,v));
//})";
//GLuint makeProgram(const char* vs, const char* fs){
//    auto c = [&](GLenum t, const char* s){GLuint x = glCreateShader(t); glShaderSource(x, 1, &s, nullptr); glCompileShader(x); return x; };
//    GLuint V = c(GL_VERTEX_SHADER, vs), F = c(GL_FRAGMENT_SHADER, fs);
//    GLuint p = glCreateProgram(); glAttachShader(p, V); glAttachShader(p, F); glLinkProgram(p);
//    glDeleteShader(V); glDeleteShader(F); return p;
//}
//
//// ============= Tile logic =============
//int wrap(int v, int n){ int r = v % n; return r < 0 ? r + n : r; }
//TileKey centerTile(int z, double lon, double lat){
//    int n = 1 << z;
//    double u = (lon + M_PI) / (2 * M_PI);
//    double v = 0.5 - log(tan(M_PI / 4 + lat / 2)) / (2 * M_PI);
//    int x = int(u * n), y = int(v * n);
//    return { z,wrap(x,n),std::clamp(y,0,n - 1) };
//}
//void requestTileIfNeeded(const TileKey& k){
//    std::lock_guard<std::mutex>lk(gInflightMut);
//    if (gInflight.insert(k).second) gDownloadQueue.push(DownloadTask{ k });
//}
//
//// ============= Camera =============
//struct Camera { double lon = 0, lat = 0, dist = 2.2; int zoom = START_ZOOM; };
//Camera cam;
//
//// ============= MAIN =============
//int main(){
//    glfwInit();
//    GLFWwindow* win = glfwCreateWindow(1280, 720, "Async OSM Globe", nullptr, nullptr);
//    glfwMakeContextCurrent(win);
//    gladLoadGLLoader((GLADloadproc)glfwGetProcAddress);
//    glEnable(GL_DEPTH_TEST);
//
//    curl_global_init(CURL_GLOBAL_ALL);
//    std::vector<std::thread> workers;
//    for (int i = 0; i < DOWNLOAD_THREADS; i++) workers.emplace_back(downloadWorker);
//
//    MegaTexture tex = createMegaTexture();
//    PBOStream pbo; initPBO(pbo);
//    Mesh sphere = makeSphere();
//    GLuint prog = makeProgram(vsSrc, fsSrc);
//    GLint uMVP = glGetUniformLocation(prog, "uMVP");
//    GLint uTex = glGetUniformLocation(prog, "uTex");
//
//    bool dragging = false; double lastX = 0, lastY = 0;
//
//    while (!glfwWindowShouldClose(win))
//    {
//        // Input
//        if (glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS)
//        {
//            if (!dragging) { dragging = true; glfwGetCursorPos(win, &lastX, &lastY); }
//            double x, y; glfwGetCursorPos(win, &x, &y);
//            cam.lon -= (x - lastX) * 0.005; cam.lat = std::clamp(cam.lat + (y - lastY) * 0.005, -1.5, 1.5);
//            lastX = x; lastY = y;
//        }
//        else dragging = false;
//        if (glfwGetKey(win, GLFW_KEY_Q) == GLFW_PRESS) { cam.zoom = std::min(MAX_ZOOM, cam.zoom + 1); }
//        if (glfwGetKey(win, GLFW_KEY_E) == GLFW_PRESS) { cam.zoom = std::max(MIN_ZOOM, cam.zoom - 1); }
//        if (glfwGetKey(win, GLFW_KEY_W) == GLFW_PRESS)cam.dist -= 0.02;
//        if (glfwGetKey(win, GLFW_KEY_S) == GLFW_PRESS)cam.dist += 0.02;
//        cam.dist = std::clamp(cam.dist, 1.6, 5.0);
//
//        // Request visible tiles
//        TileKey c = centerTile(cam.zoom, cam.lon, cam.lat);
//        int n = 1 << cam.zoom;
//        for (int dy = -REQUEST_RADIUS; dy <= REQUEST_RADIUS; dy++)
//            for (int dx = -REQUEST_RADIUS; dx <= REQUEST_RADIUS; dx++)
//            {
//                TileKey k{ cam.zoom,wrap(c.x + dx,n),std::clamp(c.y + dy,0,n - 1) };
//                requestTileIfNeeded(k);
//            }
//
//        // Upload decoded tiles
//        retireFences(pbo);
//        for (int i = 0; i < FRAME_UPLOAD_BUDGET; i++)
//        {
//            TilePacket t; if (!gDecodedTiles.try_pop(t)) break;
//            uploadTile(tex, pbo, t);
//        }
//
//        // Render
//        int w, h; glfwGetFramebufferSize(win, &w, &h);
//        glViewport(0, 0, w, h);
//        glClearColor(0.05, 0.06, 0.08, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
//
//        glm::mat4 P = glm::perspective(glm::radians(45.0f), (float)w / h, 0.01f, 100.f);
//        glm::mat4 V = glm::translate(glm::mat4(1), glm::vec3(0, 0, -(float)cam.dist));
//        V = glm::rotate(V, (float)cam.lat, glm::vec3(1, 0, 0));
//        V = glm::rotate(V, (float)cam.lon, glm::vec3(0, 1, 0));
//        glm::mat4 MVP = P * V;
//
//        glUseProgram(prog);
//        glUniformMatrix4fv(uMVP, 1, GL_FALSE, glm::value_ptr(MVP));
//        glBindTextureUnit(0, tex.id);
//        glUniform1i(uTex, 0);
//        glBindVertexArray(sphere.vao);
//        glDrawElements(GL_TRIANGLES, sphere.count, GL_UNSIGNED_INT, 0);
//        glGenerateTextureMipmap(tex.id);
//
//        glfwSwapBuffers(win);
//        glfwPollEvents();
//    }
//
//    gQuit = true;
//    for (auto& th : workers)th.join();
//    curl_global_cleanup();
//    glfwTerminate();
//    return 0;
//}
