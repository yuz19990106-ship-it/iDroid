// SPDX-License-Identifier: GPL-3.0-or-later
//
// [idroid-custom:stealth]
// Standalone kernel-level jailbreak/emulation stealth policy included once by kernel/path.cpp.
// Keeping this logic out of upstream files minimizes merge conflicts when tracking tiann/iDroid.

namespace idroid::path {
namespace {

bool g_stealth_active = false;

bool stealth_path_eq_or_prefix(const char* p, const char* prefix) {
  size_t n = strlen(prefix);
  return strncmp(p, prefix, n) == 0 && (p[n] == '\0' || p[n] == '/');
}

bool stealth_match_token_ci(std::string_view hay, std::string_view needle) {
  if (needle.empty() || hay.size() != needle.size()) return false;
  for (size_t i = 0; i < hay.size(); ++i) {
    char a = hay[i], b = needle[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
    if (a != b) return false;
  }
  return true;
}

bool stealth_read_host_small(const char* host_path, char* buf, size_t cap, size_t* out_len) {
  *out_len = 0;
  int fd = open(host_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return false;
  size_t total = 0;
  while (total + 1 < cap) {
    ssize_t r = read(fd, buf + total, cap - 1 - total);
    if (r <= 0) break;
    total += static_cast<size_t>(r);
  }
  close(fd);
  buf[total] = '\0';
  *out_len = total;
  return total > 0;
}

bool stealth_bytes_contain_apple_bundle_id(const char* buf, size_t len) {
  static constexpr const char kPfx[] = "com.apple.";
  static constexpr size_t kPfxLen = sizeof(kPfx) - 1;
  for (size_t i = 0; i + kPfxLen < len; ++i) {
    if (memcmp(buf + i, kPfx, kPfxLen) != 0) continue;
    const char* rest = buf + i + kPfxLen;
    size_t rem = len - (i + kPfxLen);
    if ((rem >= 8 && memcmp(rest, "installd", 8) == 0) ||
        (rem >= 19 && memcmp(rest, "MobileInstallation.", 19) == 0) ||
        (rem >= 25 && memcmp(rest, "mobile_container_manager.", 25) == 0)) {
      continue;
    }
    return true;
  }
  return false;
}

bool stealth_is_builtin_jb_tool_app(std::string_view app_dir) {
  static constexpr const char* kTools[] = {
      "Sileo.app", "Zebra.app", "Filza.app", "NewTerm.app",
      "TrollStore.app", "iDroidHelper.app", "Cydia.app",
  };
  for (const char* t : kTools) {
    if (stealth_match_token_ci(app_dir, t)) return true;
  }
  return false;
}

}  // namespace

bool stealth_active() { return g_stealth_active; }

void set_stealth(bool active) { g_stealth_active = active; }

bool stealth_would_hide_exe(const char* canonical_exe_path) {
  if (!canonical_exe_path || canonical_exe_path[0] != '/') return false;
  const char* apps_pfx = nullptr;
  if (strncmp(canonical_exe_path, "/private/var/containers/Bundle/Application/", 43) == 0)
    apps_pfx = canonical_exe_path + 43;
  else if (strncmp(canonical_exe_path, "/var/containers/Bundle/Application/", 35) == 0)
    apps_pfx = canonical_exe_path + 35;
  else
    return false;

  const char* uuid_slash = strchr(apps_pfx, '/');
  if (!uuid_slash || uuid_slash == apps_pfx) return false;
  const char* app_start = uuid_slash + 1;
  const char* app_slash = strchr(app_start, '/');
  if (!app_slash || app_slash <= app_start) return false;
  std::string_view app_dir(app_start, static_cast<size_t>(app_slash - app_start));
  if (!app_dir.ends_with(".app")) return false;
  std::string_view app_stem = app_dir.substr(0, app_dir.size() - 4);

  const char* base = strrchr(canonical_exe_path, '/');
  std::string_view exe_name(base ? base + 1 : canonical_exe_path);

  // Identify Apple first-party apps (com.apple.*) vs third-party App Store / sideloaded apps.
  bool is_apple_first_party = false;
  char probe_host[kMax];
  size_t container_len = static_cast<size_t>(uuid_slash - canonical_exe_path);
  char probe_guest[kMax];
  bool has_itunes_meta = false;
  if (container_len + 64 < sizeof probe_guest) {
    memcpy(probe_guest, canonical_exe_path, container_len);
    snprintf(probe_guest + container_len, sizeof probe_guest - container_len,
             "/iTunesMetadata.plist");
    if (to_host(probe_guest, probe_host) && access(probe_host, F_OK) == 0) {
      has_itunes_meta = true;
    }
    if (!has_itunes_meta) {
      snprintf(probe_guest + container_len, sizeof probe_guest - container_len,
               "/.com.apple.mobile_container_manager.metadata.plist");
      if (to_host(probe_guest, probe_host)) {
        char mbuf[4096];
        size_t mlen = 0;
        if (stealth_read_host_small(probe_host, mbuf, sizeof mbuf, &mlen)) {
          if (stealth_bytes_contain_apple_bundle_id(mbuf, mlen)) is_apple_first_party = true;
        }
      }
    }
  }

  // Optional user override file: /private/var/mobile/Library/Preferences/idroid-hide.conf
  // Lines:
  //   MODE=blacklist   -> only hide apps explicitly listed (default: hide all 3rd-party apps)
  //   !Name            -> unhide / allow jailbreak & tweaks for Name (matches exe or App.app or App)
  //   Name             -> force hide Name
  bool blacklist_mode = false;
  bool explicit_allow = false;
  bool explicit_hide = false;
  char conf_host[kMax];
  if (to_host("/private/var/mobile/Library/Preferences/idroid-hide.conf", conf_host)) {
    char cbuf[16384];
    size_t clen = 0;
    if (stealth_read_host_small(conf_host, cbuf, sizeof cbuf, &clen)) {
      size_t pos = 0;
      while (pos < clen) {
        size_t eol = pos;
        while (eol < clen && cbuf[eol] != '\n' && cbuf[eol] != '\r') ++eol;
        size_t s = pos, e = eol;
        while (s < e && (cbuf[s] == ' ' || cbuf[s] == '\t')) ++s;
        while (e > s && (cbuf[e - 1] == ' ' || cbuf[e - 1] == '\t')) --e;
        if (e > s && cbuf[s] != '#') {
          std::string_view line(cbuf + s, e - s);
          if (line == "MODE=blacklist") {
            blacklist_mode = true;
          } else if (line[0] == '!') {
            std::string_view tok = line.substr(1);
            if (tok == "*" || stealth_match_token_ci(exe_name, tok) ||
                stealth_match_token_ci(app_dir, tok) || stealth_match_token_ci(app_stem, tok)) {
              explicit_allow = true;
            }
          } else {
            if (line == "*" || stealth_match_token_ci(exe_name, line) ||
                stealth_match_token_ci(app_dir, line) || stealth_match_token_ci(app_stem, line)) {
              explicit_hide = true;
            }
          }
        }
        pos = eol;
        while (pos < clen && (cbuf[pos] == '\n' || cbuf[pos] == '\r')) ++pos;
      }
    }
  }

  if (explicit_allow) return false;
  if (explicit_hide) return true;
  if (blacklist_mode) return false;
  if (is_apple_first_party) return false;
  if (stealth_is_builtin_jb_tool_app(app_dir)) return false;
  return true;
}

bool stealth_path_hidden(const char* p) {
  if (!p || p[0] != '/') return false;
  static constexpr const char* kHiddenPrefixes[] = {
      "/var/jb",
      "/private/var/jb",
      "/bin/sh",
      "/bin/bash",
      "/usr/sbin/sshd",
      "/usr/bin/ssh",
      "/usr/libexec/sftp-server",
      "/etc/apt",
      "/private/etc/apt",
      "/Library/MobileSubstrate",
      "/Library/dpkg",
      "/var/lib/dpkg",
      "/private/var/lib/dpkg",
      "/var/lib/apt",
      "/private/var/lib/apt",
      "/var/lib/cydia",
      "/private/var/lib/cydia",
      "/var/cache/apt",
      "/private/var/cache/apt",
      "/var/log/syslog",
      "/private/var/log/syslog",
      "/var/log/redwood_fpdec.log",
      "/private/var/log/redwood_fpdec.log",
      "/Applications/Cydia.app",
      "/Applications/Sileo.app",
      "/Applications/Zebra.app",
      "/Applications/Filza.app",
      "/Applications/FakeCarrier.app",
      "/Applications/Icy.app",
      "/Applications/IntelliScreen.app",
      "/Applications/MxTube.app",
      "/Applications/RockApp.app",
      "/Applications/SBSettings.app",
      "/Applications/WinterBoard.app",
      "/Applications/blackra1n.app",
      "/var/hakios",
      "/private/var/hakios",
      "/var/hakios_sapd",
      "/private/var/hakios_sapd",
      "/var/idroid",
      "/private/var/idroid",
      "/var/db/idroid",
      "/private/var/db/idroid",
      "/System/Library/Caches/idroid",
      "/var/mobile/Library/Preferences/idroid-hide.conf",
      "/private/var/mobile/Library/Preferences/idroid-hide.conf",
      "/var/mobile/Library/Leporid",
      "/private/var/mobile/Library/Leporid",
      "/usr/libexec/libidroid_store.dylib",
      "/private/var/tmp/appstore_diag.log",
      "/private/var/tmp/store_console.log",
      "/private/var/tmp/akd_gsa_diag.log",
      "/private/var/tmp/rw_storefront.txt",
      "/var/tmp/appstore_diag.log",
      "/var/tmp/store_console.log",
      "/var/tmp/akd_gsa_diag.log",
      "/var/tmp/rw_storefront.txt",
      "/private/var/containers/Bundle/Application/.rw_fpdec_armed",
      "/var/containers/Bundle/Application/.rw_fpdec_armed",
      "/.installed_dopamine",
      "/.procursus_strapped",
      "/.bootstrapped_electra",
      "/.cydia_no_stash",
      "/private/preboot/DiagnosticsSupport",
      "/var/preboot/DiagnosticsSupport",
  };
  for (const char* pfx : kHiddenPrefixes) {
    if (stealth_path_eq_or_prefix(p, pfx)) return true;
  }
  if (strncmp(p, "/usr/libexec/redwood_", 21) == 0 ||
      strncmp(p, "/usr/libexec/idroid-", 20) == 0 ||
      strncmp(p, "/dev/idroid-", 12) == 0 ||
      strncmp(p, "/var/tmp/leporid", 16) == 0 ||
      strncmp(p, "/private/var/tmp/leporid", 24) == 0) {
    return true;
  }
  if (strstr(p, "/Sileo.app") != nullptr ||
      strstr(p, "SileoStore") != nullptr ||
      strstr(p, "/.rw_fpdec_armed") != nullptr) {
    return true;
  }
  return false;
}

bool stealth_write_denied(const char* p) {
  if (!g_stealth_active || !p || p[0] != '/') return false;
  if (stealth_path_eq_or_prefix(p, "/private/var/mobile/Containers") ||
      stealth_path_eq_or_prefix(p, "/var/mobile/Containers") ||
      stealth_path_eq_or_prefix(p, "/private/var/mobile/Media") ||
      stealth_path_eq_or_prefix(p, "/var/mobile/Media") ||
      stealth_path_eq_or_prefix(p, "/private/var/containers/Data") ||
      stealth_path_eq_or_prefix(p, "/var/containers/Data") ||
      stealth_path_eq_or_prefix(p, "/private/var/containers/Shared") ||
      stealth_path_eq_or_prefix(p, "/var/containers/Shared") ||
      stealth_path_eq_or_prefix(p, "/dev")) {
    return false;
  }
  return true;
}

}  // namespace idroid::path
