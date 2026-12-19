// The import of the player's ROM on the device: Main.java runs importGame on a thread of its own
// and polls the progress; romcore::import_romfs (romtool/src/romcore.h, built into the app with
// -DROMTOOL_NO_MAIN) checks and copies in one pass. One import at a time (g_mu); a stop names
// the import it is for (`id`, increasing in the process), so a stop from an activity that has
// gone cannot stop the next activity's import, nor a late stop an earlier one's successor.
#include <android/log.h>
#include <jni.h>
#include <time.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>

#include "romcore.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "MSR", __VA_ARGS__)

namespace {

std::mutex g_mu;                        // held by the running import
std::atomic<uint64_t> g_done{0}, g_total{0};
std::atomic<int64_t> g_stop{0};         // imports with an id up to this one stop

struct Ctx {
  int64_t id;
};

bool on_progress(void* ctx, uint64_t done, uint64_t total) {
  g_total.store(total);
  g_done.store(done);
  return static_cast<Ctx*>(ctx)->id > g_stop.load();
}

int64_t now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

}  // namespace

// "<kind>\n<romfs size>\n<detail>"; kind is romcore::kind_name's. out_dir must exist.
extern "C" JNIEXPORT jstring JNICALL Java_dev_msr_app_Main_importGame(
    JNIEnv* env, jclass, jstring rom, jstring out_dir, jlong id) {
  const char* r = env->GetStringUTFChars(rom, nullptr);
  const char* o = env->GetStringUTFChars(out_dir, nullptr);
  // Kept past the return: tests/app's stand-in NewStringUTF keeps the pointer, JNI copies it.
  static thread_local std::string result;
  {
    std::lock_guard<std::mutex> l(g_mu);
    g_done.store(0);
    g_total.store(0);
    Ctx ctx{int64_t(id)};
    const int64_t t0 = now_ms();
    romcore::Check c;
    if (ctx.id <= g_stop.load()) {
      // import_romfs's promise holds here too: nothing of an earlier import is left.
      std::error_code ec;
      for (const char* n : {"romfs.bin", "romfs.bin.part", "code.elf", "code.elf.part"})
        std::filesystem::remove(std::filesystem::path(o) / n, ec);
      c.kind = romcore::Kind::stopped;
      c.detail = "stopped before it began";
    } else {
      LOG("import %lld: %s into %s", (long long)id, r, o);
      c = romcore::import_romfs(r, o, on_progress, &ctx);
    }
    // A refusal's detail may quote hashes read from the ROM ("expected <hex> got <hex>"): no
    // ROM-derived bytes in logs or results, so it is cut there, for logcat and Java.
    if (const size_t at = c.detail.find(" expected "); at != std::string::npos)
      c.detail.resize(at);
    LOG("import %lld: %s %llu B in %lld ms%s%s", (long long)id, romcore::kind_name(c.kind),
        (unsigned long long)c.romfs_size, (long long)(now_ms() - t0), c.detail.empty() ? "" : ": ",
        c.detail.c_str());
    result = std::string(romcore::kind_name(c.kind)) + "\n" + std::to_string(c.romfs_size) + "\n" +
             c.detail;
  }
  env->ReleaseStringUTFChars(rom, r);
  env->ReleaseStringUTFChars(out_dir, o);
  return env->NewStringUTF(result.c_str());
}

// The running import's bytes hashed so far, and of how many (0 before its tree is read).
extern "C" JNIEXPORT jlong JNICALL Java_dev_msr_app_Main_importDone(JNIEnv*, jclass) {
  return jlong(g_done.load());
}
extern "C" JNIEXPORT jlong JNICALL Java_dev_msr_app_Main_importTotal(JNIEnv*, jclass) {
  return jlong(g_total.load());
}

// Stops the import `id` (and any earlier one) at its next progress report; it then leaves nothing.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_importStop(JNIEnv*, jclass,
                                                                    jlong id) {
  int64_t was = g_stop.load();
  while (was < id && !g_stop.compare_exchange_weak(was, id)) {
  }
}
