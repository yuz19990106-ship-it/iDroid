// SPDX-License-Identifier: GPL-3.0-or-later

#include "identity.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#include <cstring>
#include <string>

#include "path.h"

namespace idroid::identity {
namespace {

Identity g_id;
char g_root_machine[32] = "iPhone14,7";
bool g_loaded = false;
bool g_model_overridden = false;
unsigned g_scale = 3;

void set(char* dst, size_t cap, const char* v) { snprintf(dst, cap, "%s", v); }

void apply(const char* k, const char* v) {
  if (!*v) return;
  if (!strcmp(k, "machine")) {
    set(g_id.machine, sizeof g_id.machine, v);
    set(g_root_machine, sizeof g_root_machine, v);
  }
  else if (!strcmp(k, "board")) set(g_id.board, sizeof g_id.board, v);
  else if (!strcmp(k, "target_type")) set(g_id.target_type, sizeof g_id.target_type, v);
  else if (!strcmp(k, "hostname")) set(g_id.hostname, sizeof g_id.hostname, v);
  else if (!strcmp(k, "os_build")) set(g_id.os_build, sizeof g_id.os_build, v);
  else if (!strcmp(k, "os_version")) set(g_id.os_version, sizeof g_id.os_version, v);
  else if (!strcmp(k, "kern_version")) set(g_id.kern_version, sizeof g_id.kern_version, v);
  else if (!strcmp(k, "panel_width")) g_id.panel_width = static_cast<uint32_t>(atoi(v));
  else if (!strcmp(k, "panel_height")) g_id.panel_height = static_cast<uint32_t>(atoi(v));
  else if (!strcmp(k, "panel_ppi")) g_id.panel_ppi = static_cast<uint32_t>(atoi(v));
}

}  // namespace

const Identity& get() {
  if (g_loaded) return g_id;
  g_loaded = true;
  char hp[path::kMax];
  if (path::resolve("/System/Library/Caches/idroid/identity", true, hp) != 0) return g_id;
  int fd = open(hp, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return g_id;
  char buf[2048];
  ssize_t n = read(fd, buf, sizeof buf - 1);
  close(fd);
  if (n <= 0) return g_id;
  buf[n] = 0;
  for (char* line = buf; line && *line;) {
    char* nl = strchr(line, '\n');
    if (nl) *nl = 0;
    if (char* eq = strchr(line, '=')) {
      *eq = 0;
      apply(line, eq + 1);
    }
    line = nl ? nl + 1 : nullptr;
  }
  if (!g_id.panel_width || !g_id.panel_height || !g_id.panel_ppi) {
    Identity phone;
    g_id.panel_width = phone.panel_width, g_id.panel_height = phone.panel_height, g_id.panel_ppi = phone.panel_ppi;
  }
  return g_id;
}

unsigned display_scale() { return g_scale; }

bool configure_device_model(const char* model) {
  if (!model || !ios()) return false;
  const char* prefix = nullptr;
  if (!strncmp(model, "iPhone", 6)) prefix = "iPhone";
  else if (!strncmp(model, "iPad", 4)) prefix = "iPad";
  else if (!strncmp(model, "iPod", 4)) prefix = "iPod";
  else return false;
  const char* rest = model + strlen(prefix);
  unsigned major = 0, minor = 0;
  if (sscanf(rest, "%2u,%2u", &major, &minor) != 2) return false;
  if (major < 1 || major > 99 || minor < 1 || minor > 99) return false;
  char canon[32];
  snprintf(canon, sizeof canon, "%s%u,%u", prefix, major, minor);
  if (strcmp(model, canon) != 0) return false;
  set(g_id.machine, sizeof g_id.machine, canon);
  g_model_overridden = true;
  return true;
}

bool model_overridden() { return g_model_overridden; }

bool sync_mobilegestalt_mode(const char* root, unsigned width, unsigned height, bool dynamic_island) {
  if (!root || !ios()) return false;
  std::string d(root);
  while (d.size() > 1 && d.back() == '/') d.pop_back();
  size_t slash = d.find_last_of('/');
  if (slash != std::string::npos) d.resize(slash ? slash : 1);
  else d = ".";
  const std::string marker = (d == "/" ? "" : d) + "/display-mode";
  const std::string cache = std::string(root) +
      "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache"
      "/Library/Caches/com.apple.MobileGestalt.plist";

  char last[96] = {};
  bool had_marker = false;
  if (FILE* f = fopen(marker.c_str(), "r")) {
    had_marker = true;
    if (!fgets(last, sizeof last, f)) last[0] = 0;
    fclose(f);
  }

  // Ordinary iPad boots have no display-mode marker: leave their cache untouched unless an
  // override is active or an earlier override marker must be cleared.
  if (!phone() && !model_overridden()) {
    if (!had_marker) return false;
    if (unlink(cache.c_str()) == 0 || errno == ENOENT) {
      unlink(marker.c_str());
      return true;
    }
    return false;
  }

  char mode[96];
  if (!model_overridden()) {
    snprintf(mode, sizeof mode, "%ux%u@%u%s\n", width, height, display_scale(),
             dynamic_island ? " island" : "");
  } else {
    snprintf(mode, sizeof mode, "%ux%u@%u%s|%s|v2\n", width, height, display_scale(),
             dynamic_island ? " island" : "", get().machine);
  }
  if (!had_marker || strcmp(last, mode) != 0) {
    if (unlink(cache.c_str()) == 0 || errno == ENOENT) {
      if (FILE* f = fopen(marker.c_str(), "w")) {
        fputs(mode, f);
        fclose(f);
      }
      return true;
    }
  }
  return false;
}

bool configure_display(const char* spec) {
  if (!phone()) return false;
  // PhoneDisplay rounds to even points from the stock aspect through 21:9, or 22.5:9
  // when the app's Immersive setting is on. Its WIDTHS are these
  // (PhoneDisplayTest and tests/host/identitytest.cpp check both sides).
  unsigned w, h, scale;
  if (sscanf(spec, "%4ux%4u@%1u", &w, &h, &scale) != 3) return false;
  for (unsigned points : {320u, 346u, 360u, 390u, 406u, 460u, 520u}) {
    if ((scale == 2 || scale == 3) && w == points * scale && h % (2 * scale) == 0 &&
        h >= 2 * ((points * 422 + 195) / 390) * scale && h <= 2 * ((points * 5 + 2) / 4) * scale) {
      char mode[32];
      snprintf(mode, sizeof mode, "%ux%u@%u", w, h, scale);
      if (strcmp(spec, mode)) continue;
      g_id.panel_width = w;
      g_id.panel_height = h;
      g_id.panel_ppi = (460 * w + 585) / 1170;
      g_scale = scale;
      return true;
    }
  }
  return false;
}

bool phone() { get(); return strncmp(g_root_machine, "iPhone", 6) == 0; }
bool homeview() { get(); return strcmp(g_root_machine, "HomeAccessory17,1") == 0; }
bool tv() {
  get();
  return strncmp(g_root_machine, "AppleTV", 7) == 0 || homeview();
}
bool watch() { get(); return strncmp(g_root_machine, "Watch", 5) == 0; }
bool mac() { get(); return strncmp(g_root_machine, "Mac", 3) == 0; }

bool ios() { return phone() || strncmp(g_root_machine, "iPad", 4) == 0; }

const HardwareProfile& hardware_profile() {
  static HardwareProfile profile;
  static bool initialized = false;
  if (initialized) return profile;
  initialized = true;
  if (!phone()) return profile;

  const char* m = get().machine;
  unsigned major = 14, minor = 7;
  if (strncmp(m, "iPhone", 6) == 0) {
    (void)sscanf(m + 6, "%u,%u", &major, &minor);
  }

  profile.active = true;
  // All modern Apple Silicon iPhones (A12 through A18 Pro) are 6-core (2P + 4E) with 128-byte cachelines.
  profile.total_cpus = 6;
  profile.p_cpus = 2;
  profile.e_cpus = 4;
  profile.cacheline_size = 128;

  // Match nominal RAM reported by XNU (16 KiB aligned, post-carveout) for the emulated iPhone generation.
  // iPhone14,7 (iPhone 14, D27AP, A15): 6 GB nominal -> 5,962,661,888 bytes (~5.55 GiB).
  // iPhone16,* / iPhone17,* (A17/A18): 8 GB nominal -> 8,053,063,680 bytes (~7.50 GiB).
  // iPhone13,1 / iPhone13,2 / iPhone14,4 / iPhone14,5 (4 GB nominal): 3,962,159,104 bytes.
  if (major >= 16) {
    profile.memsize = 8053063680ULL;
    profile.memsize_usable = 7612661760ULL;
    profile.p_l1i = 196608;
    profile.p_l1d = 131072;
    profile.p_l2 = 16777216;
    profile.e_l1i = 131072;
    profile.e_l1d = 65536;
    profile.e_l2 = 4194304;
  } else if ((major == 13 && (minor == 1 || minor == 2)) ||
             (major == 14 && (minor == 4 || minor == 5))) {
    profile.memsize = 3962159104ULL;
    profile.memsize_usable = 3724541952ULL;
  } else {
    // iPhone 14 (iPhone14,7 / 14,8 / 15,* / 14,2 / 14,3 / 13,3 / 13,4): 6 GB nominal, A15/A16 cache sizes.
    profile.memsize = 5962661888ULL;
    profile.memsize_usable = 5611765760ULL;
    profile.p_l1i = 196608;
    profile.p_l1d = 131072;
    profile.p_l2 = 12582912;
    profile.e_l1i = 131072;
    profile.e_l1d = 65536;
    profile.e_l2 = 4194304;
  }
  return profile;
}

}  // namespace idroid::identity
