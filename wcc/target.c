// Target data model configuration (ILP32 wasm32 vs LP64 native/cross).

#include "wcc.h"

static const TargetConfig cfg_wasm32 = {
  .kind = TGT_WASM32,
  .ir_target_name = "Wasm32",
  .ptr_size = 4,
  .ptr_align = 4,
  .long_size = 4,
  .long_align = 4,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = true,
  .sys_include_subdir = "wasi",
  .user_label_prefix = "",
};

static const TargetConfig cfg_linux_x86_64 = {
  .kind = TGT_LINUX_X86_64,
  .ir_target_name = "LinuxX86_64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 16,
  .ldouble_align = 16,
  .ldouble_format = LDOUBLE_X87,
  .link_embedded_libc = false,
  .sys_include_subdir = "linux-x86_64",
  .user_label_prefix = "",
};

static const TargetConfig cfg_linux_arm64 = {
  .kind = TGT_LINUX_ARM64,
  .is_char_unsigned = true,
  .ir_target_name = "LinuxArm64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 16,
  .ldouble_align = 16,
  .ldouble_format = LDOUBLE_BINARY128,
  .link_embedded_libc = false,
  .sys_include_subdir = "linux-arm64",
  .user_label_prefix = "",
};

static const TargetConfig cfg_darwin_x86_64 = {
  .kind = TGT_DARWIN_X86_64,
  .ir_target_name = "DarwinX86_64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 16,
  .ldouble_align = 16,
  .ldouble_format = LDOUBLE_X87,
  .link_embedded_libc = false,
  .sys_include_subdir = "darwin-arm64",
  .user_label_prefix = "_",
};

static const TargetConfig cfg_darwin_arm64 = {
  .kind = TGT_DARWIN_ARM64,
  .ir_target_name = "DarwinArm64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = false,
  .sys_include_subdir = "darwin-arm64",
  .user_label_prefix = "_",
};

static const TargetConfig cfg_ios_arm64 = {
  .kind = TGT_IOS_ARM64,
  .ir_target_name = "IosArm64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = false,
  .sys_include_subdir = "darwin-arm64",
  .user_label_prefix = "_",
};

static const TargetConfig cfg_windows_x86_64 = {
  .kind = TGT_WINDOWS_X86_64,
  .ir_target_name = "WindowsX86_64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 4,
  .long_align = 4,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = false,
  .sys_include_subdir = "windows-x86_64",
  .user_label_prefix = "",
};

static const TargetConfig cfg_windows_arm64 = {
  .kind = TGT_WINDOWS_ARM64,
  .ir_target_name = "WindowsArm64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 4,
  .long_align = 4,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = false,
  .sys_include_subdir = "windows-x86_64",
  .user_label_prefix = "",
};

static const TargetConfig cfg_gpu64 = {
  .kind = TGT_GPU64,
  .ir_target_name = "Gpu64",
  .ptr_size = 8,
  .ptr_align = 8,
  .long_size = 8,
  .long_align = 8,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = false,
  .sys_include_subdir = "linux-x86_64",
  .user_label_prefix = "",
};

TargetConfig target = {
  .kind = TGT_WASM32,
  .ir_target_name = "Wasm32",
  .ptr_size = 4,
  .ptr_align = 4,
  .long_size = 4,
  .long_align = 4,
  .ldouble_size = 8,
  .ldouble_align = 8,
  .link_embedded_libc = true,
  .sys_include_subdir = "wasi",
  .user_label_prefix = "",
};

static const TargetConfig *host_native_target(void) {
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
  return &cfg_darwin_arm64;
#elif defined(__linux__) && (defined(__aarch64__) || defined(__arm64__))
  return &cfg_linux_arm64;
#else
  return &cfg_linux_x86_64;
#endif
}

void init_target(const char *spec) {
  if (!spec || !strcmp(spec, "wasm") || !strcmp(spec, "wasm32") ||
      !strcmp(spec, "wasm32-wasi")) {
    target = cfg_wasm32;
  } else if (!strcmp(spec, "njvm") || !strcmp(spec, "native")) {
    target = *host_native_target();
  } else if (!strcmp(spec, "linux-x86_64")) {
    target = cfg_linux_x86_64;
  } else if (!strcmp(spec, "linux-arm64") || !strcmp(spec, "linux-aarch64")) {
    target = cfg_linux_arm64;
  } else if (!strcmp(spec, "darwin-x86_64") || !strcmp(spec, "macos-x86_64")) {
    target = cfg_darwin_x86_64;
  } else if (!strcmp(spec, "darwin-arm64") || !strcmp(spec, "macos-arm64") || !strcmp(spec, "darwin-aarch64")) {
    target = cfg_darwin_arm64;
  } else if (!strcmp(spec, "ios-arm64")) {
    target = cfg_ios_arm64;
  } else if (!strcmp(spec, "windows-x86_64") || !strcmp(spec, "win64") || !strcmp(spec, "x86_64-windows")) {
    target = cfg_windows_x86_64;
  } else if (!strcmp(spec, "windows-arm64") || !strcmp(spec, "windows-aarch64")) {
    target = cfg_windows_arm64;
  } else if (!strcmp(spec, "gpu") || !strcmp(spec, "gpu64") || !strcmp(spec, "spirv")) {
    target = cfg_gpu64;
  } else {
    error("unknown target: %s", spec);
  }
  init_types();
}
