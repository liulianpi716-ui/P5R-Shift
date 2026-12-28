// The import on the phone (libp5rimport.so, loaded by ImportActivity in its own process ":import"): the player's NSP or
// XCI and keys -> the game checked (title, version 1.0.0) and its shaders extracted (p5r_shaders.cpp) and translated
// to SPIR-V (libspirvharness.so: the shader translator built with NativeAOT) into <data>/spirv. The game itself is
// read from the NSP at every start (runtime game_image.cpp): nothing else is copied.
//   Importer.run(nspFd, nspName, keysPath, titleKeysPath, dataDir, workDir, jobs) -> 0, or an error (Importer.error())
//   Importer.progress() -> {phase, done, total, hasOldCache}: 1 opening, 2 extracting, 3 translating, 4 cleaning cache, 5 done, 6 cleaning temporary files
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "nxgame.h"
#include "p5r_shaders.h"

namespace {

static std::string tid_str(uint64_t t) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)t);
    return buf;
}

bool is_supported_title(uint64_t t) {
    uint64_t base = t & ~0xFFFull;
    return base == 0x01005CA01580E000ull  // US
        || base == 0x01004B10157F2000ull  // EU
        || base == 0x0100B880154FC000ull  // JP
        || base == 0x01006BB00C6F0000ull; // Asia
}

std::atomic<int> g_phase{0}, g_done{0}, g_total{0};
std::atomic<bool> g_has_old_cache{false};
std::mutex g_error_lock;
std::string g_error;

using HarnessMain = int (*)(int, const char**);
using HarnessProgress = void (*)(int*, int*);
HarnessProgress g_harness_progress = nullptr;

void set_error(const std::string& e) {
    std::lock_guard lk(g_error_lock);
    g_error = e;
}

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

// Shader directories are flat. Count entries without a stat per file on shared storage.
int entry_count(const std::string& path, bool first_only = false) {
    int count = 0;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d))
            if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) {
                ++count;
                if (first_only) break;
            }
        closedir(d);
    }
    return count;
}

void remove_tree(const std::string& path, bool report = false) {
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            std::string p = path + "/" + n;
            struct stat st{};
            if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) remove_tree(p);
            else unlink(p.c_str());
            if (report) ++g_done;
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

int fail(const std::string& e) {
    set_error(e);
    g_phase = 0;
    return 1;
}

std::unique_ptr<nxi::GameImage> open_game(int nsp_fd, const std::string& nsp_name, const std::string& keys,
                                         const std::string& title_keys, char (&id)[17], std::string& err) {
    // 1. the game file and the keys
    std::vector<nxi::InputFile> in;
    in.push_back({nsp_name, nsp_fd});
    int kfd = open(keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (kfd < 0) { err = "cannot read prod.keys"; return nullptr; }
    in.push_back({"prod.keys", kfd});
    int tfd = title_keys.empty() ? -1 : open(title_keys.c_str(), O_RDONLY | O_CLOEXEC);
    if (tfd >= 0) in.push_back({"title.keys", tfd});
    auto game = nxi::GameImage::open(in, 0, err);
    close(kfd);
    if (tfd >= 0) close(tfd);
    if (!game) return nullptr;
    if (!is_supported_title(game->title_id())) {
        err = "unsupported Title ID: " + tid_str(game->title_id()) + " (expected Persona 5 Royal US, EU, JP, or Asia)";
        return nullptr;
    }
    auto main_it = game->exefs().find("main");
    if (main_it == game->exefs().end() || main_it->second.size() < 0x48) {
        err = "the game file has no main";
        return nullptr;
    }
    for (int i = 0; i < 8; i++) std::snprintf(id + 2 * i, 3, "%02X", main_it->second[0x40 + i]);
    return game;
}

int run(int nsp_fd, const std::string& nsp_name, const std::string& keys, const std::string& title_keys,
        const std::string& data_dir, const std::string& work_dir, int jobs) {
    g_phase = 1, g_done = 0, g_total = 0;
    set_error("");
    std::string err;
    char id[17];
    auto game = open_game(nsp_fd, nsp_name, keys, title_keys, id, err);
    if (!game) return fail(err);

    // 2. the shaders out of the game
    g_phase = 2;
    remove_tree(work_dir);
    mkdir(work_dir.c_str(), 0700);
    const std::string extracted = work_dir + "/shaders";
    long blocks = p5r::extract_shaders(*game, extracted, [](int d, int t) { g_done = d, g_total = t; }, err);
    if (blocks < 0) return fail(err);

    // 3. translated (the harness counts its own progress)
    const std::string out = data_dir + "/spirv", old = data_dir + "/spirv.old";
    g_has_old_cache = entry_count(out, true) || entry_count(old, true);
    void* lib = dlopen("libspirvharness.so", RTLD_NOW);
    if (!lib) return fail(std::string("the shader translator is missing: ") + dlerror());
    auto harness = reinterpret_cast<HarnessMain>(dlsym(lib, "spirv_harness_main"));
    g_harness_progress = reinterpret_cast<HarnessProgress>(dlsym(lib, "spirv_harness_progress"));
    if (!harness || !g_harness_progress) return fail("the shader translator is incomplete");
    const std::string out_new = data_dir + "/spirv.new";
    remove_tree(out_new);
    int num_jobs = std::clamp(jobs > 0 ? jobs : 4, 1, 4);
    std::string jobs_s = std::to_string(num_jobs);
    const char* args[] = {"--batch", extracted.c_str(), "--out", out_new.c_str(), "--jobs", jobs_s.c_str(), "--no-val"};
    g_done = 0, g_total = int(blocks), g_phase = 3;
    int rc = harness(int(sizeof args / sizeof args[0]), args);
    if (rc != 0) return fail("the shader translation failed (code " + std::to_string(rc) + ")");

    // 4. in place of the old set; a note of what it was made from
    FILE* note = std::fopen((out_new + "/import.txt").c_str(), "w");
    if (!note) return fail("cannot create shader cache record");
    int written = std::fprintf(note, "%s\n%s\n%ld shaders\n", nsp_name.c_str(), id, blocks);
    if (std::fclose(note) != 0 || written < 0) return fail("cannot save shader cache record");
    if (g_has_old_cache) {
        g_done = 0, g_total = 0, g_phase = 4;
        g_total = entry_count(old) + entry_count(out);
        remove_tree(old, true);
        if (rename(out.c_str(), old.c_str()) != 0 && errno != ENOENT) return fail("cannot replace " + out);
    }
    if (rename(out_new.c_str(), out.c_str()) != 0) {
        if (g_has_old_cache) rename(old.c_str(), out.c_str());
        return fail("cannot write " + out);
    }
    if (g_has_old_cache) remove_tree(old, true);
    g_phase = 6;
    remove_tree(work_dir);
    g_phase = 5;
    return 0;
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_io_github_p5rrecomp_Importer_identify(JNIEnv* env, jclass, jint fd, jstring name,
                                                                    jstring keys, jstring title_keys) {
    char id[17];
    std::string err;
    auto game = open_game(fd, jstr(env, name), jstr(env, keys), jstr(env, title_keys), id, err);
    return game ? env->NewStringUTF(id) : nullptr;
}

JNIEXPORT jint JNICALL Java_io_github_p5rrecomp_Importer_run(JNIEnv* env, jclass, jint nsp_fd, jstring nsp_name,
                                                             jstring keys, jstring title_keys, jstring data_dir,
                                                             jstring work_dir, jint jobs) {
    return run(nsp_fd, jstr(env, nsp_name), jstr(env, keys), jstr(env, title_keys), jstr(env, data_dir),
               jstr(env, work_dir), jobs);
}

JNIEXPORT jintArray JNICALL Java_io_github_p5rrecomp_Importer_progress(JNIEnv* env, jclass) {
    int v[4] = {g_phase.load(), g_done.load(), g_total.load(), g_has_old_cache.load()};
    if (v[0] == 3 && g_harness_progress) g_harness_progress(&v[1], &v[2]);
    jintArray a = env->NewIntArray(4);
    env->SetIntArrayRegion(a, 0, 4, v);
    return a;
}

JNIEXPORT jstring JNICALL Java_io_github_p5rrecomp_Importer_error(JNIEnv* env, jclass) {
    std::lock_guard lk(g_error_lock);
    return env->NewStringUTF(g_error.c_str());
}

}  // extern "C"
