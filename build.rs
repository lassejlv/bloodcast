//! Builds the native code for the target system and links what it needs.

use std::env;

const MACOS_SOURCES: [&str; 20] = [
    "native/macos/Launcher.m",
    "native/macos/Controls.m",
    "native/macos/Rendering.m",
    "native/macos/GlassMenu.m",
    "native/macos/Toast.m",
    "native/macos/SignIn.m",
    "native/macos/Pictures.m",
    "native/macos/Markdown.m",
    "native/macos/Extension.m",
    "native/macos/Form.m",
    "native/macos/MenuBar.m",
    "native/macos/Dialogs.m",
    "native/macos/Settings.m",
    "native/macos/Onboarding.m",
    "native/macos/Permissions.m",
    "native/macos/WindowManagement.m",
    "native/macos/Clipboard.m",
    "native/macos/Snippets.m",
    "native/macos/Updates.m",
    "native/macos/EmojiGrid.m",
];

const MACOS_FRAMEWORKS: [&str; 10] = [
    "AppKit",
    "Carbon",
    "QuartzCore",
    "CoreGraphics",
    "CoreServices",
    "ApplicationServices",
    "ImageIO",
    "NaturalLanguage",
    "AuthenticationServices",
    "ServiceManagement",
];

const WINDOWS_C_SOURCES: [&str; 8] = [
    "native/windows/windows.c",
    "native/windows/images.c",
    "native/windows/drawing.c",
    "native/windows/page.c",
    "native/windows/motion.c",
    "native/windows/management.c",
    "native/windows/dialogs.c",
    "native/windows/clipboard.c",
];

const WINDOWS_SOURCES: [&str; 6] = [
    "native/windows/canvas.cpp",
    "native/windows/form.cpp",
    "native/windows/menu.cpp",
    "native/windows/pictures.cpp",
    "native/windows/shell.cpp",
    "native/windows/tray.cpp",
];

const WINDOWS_LIBRARIES: [&str; 22] = [
    "user32",
    "gdi32",
    "shell32",
    "comctl32",
    "dwmapi",
    "ole32",
    "oleaut32",
    "uxtheme",
    "windowscodecs",
    "msimg32",
    "uuid",
    "d2d1",
    "dwrite",
    "winhttp",
    "crypt32",
    "shlwapi",
    "advapi32",
    "powrprof",
    "setupapi",
    "cfgmgr32",
    "uiautomationcore",
    "windowsapp",
];

const LINUX_SOURCES: [&str; 14] = [
    "native/linux/gtk.c",
    "native/linux/page.c",
    "native/linux/extension.c",
    "native/linux/pictures.c",
    "native/linux/detail.c",
    "native/linux/form.c",
    "native/linux/markdown.c",
    "native/linux/json.c",
    "native/linux/toast.c",
    "native/linux/settings.c",
    "native/linux/dialogs.c",
    "native/linux/clipboard.c",
    "native/linux/hotkeys.c",
    "native/linux/management.c",
];

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    let system = env::var("CARGO_CFG_TARGET_OS").expect("Cargo names the target system");
    println!("cargo:rerun-if-changed=native/{system}");
    match system.as_str() {
        "macos" => macos(),
        "linux" => linux(),
        "windows" => windows(),
        _ => panic!("Cuebar runs on macOS, Linux and Windows, not {system}"),
    }
}

fn macos() {
    let mut build = cc::Build::new();
    build
        .files(MACOS_SOURCES)
        .flag("-fobjc-arc")
        .flag("-std=c23")
        .extra_warnings(false)
        .compile("cuebar_native");
    for framework in MACOS_FRAMEWORKS {
        println!("cargo:rustc-link-lib=framework={framework}");
    }
    link_clang_runtime(&build);
}

/// link the clang runtime like clang itself would
///
/// `@available` checks call `__isPlatformVersionAtLeast`, which rustc links with `-nodefaultlibs`
/// and fat LTO strips from std, so release builds need it from here
///
/// @param build the build that compiled the native code
fn link_clang_runtime(build: &cc::Build) {
    let output = build
        .get_compiler()
        .to_command()
        .arg("--print-runtime-dir")
        .output()
        .expect("the C compiler runs");
    assert!(
        output.status.success(),
        "the C compiler names its runtime folder"
    );
    let folder = String::from_utf8(output.stdout).expect("the runtime folder is UTF-8");
    println!("cargo:rustc-link-search=native={}", folder.trim());
    println!("cargo:rustc-link-lib=static=clang_rt.osx");
}

fn linux() {
    // Cargo passes libraries on in this order, and the native code has to come before what it uses.
    let packages = ["gtk+-3.0", "json-glib-1.0", "libsoup-3.0", "x11"].map(|name| {
        pkg_config::Config::new()
            .cargo_metadata(false)
            .probe(name)
            .unwrap_or_else(|error| {
                panic!(
                    "install the GTK 3, JSON-GLib, libsoup 3 and X11 development packages: {error}"
                )
            })
    });
    cc::Build::new()
        .files(LINUX_SOURCES)
        .includes(packages.iter().flat_map(|package| &package.include_paths))
        .extra_warnings(false)
        .compile("cuebar_native");
    for package in &packages {
        for path in &package.link_paths {
            println!("cargo:rustc-link-search=native={}", path.display());
        }
        for library in &package.libs {
            println!("cargo:rustc-link-lib={library}");
        }
    }
}

fn windows() {
    let environment = env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
    assert_eq!(
        environment, "msvc",
        "the Windows code needs the MSVC build tools and the Windows SDK"
    );
    build_windows("CC", cc::Build::new().files(WINDOWS_C_SOURCES)).compile("cuebar_native");
    build_windows(
        "CXX",
        cc::Build::new()
            .cpp(true)
            .files(WINDOWS_SOURCES)
            .std("c++17")
            .flag("/EHsc"),
    )
    .compile("cuebar_shell");
    for library in WINDOWS_LIBRARIES {
        println!("cargo:rustc-link-lib={library}");
    }
    // comctl32 has to load after bc_open has asked for its current version.
    println!("cargo:rustc-link-arg=/DELAYLOAD:comctl32.dll");
    println!("cargo:rustc-link-lib=delayimp");
    let root = env::var("CARGO_MANIFEST_DIR").expect("Cargo names the package folder");
    println!("cargo:rustc-link-arg-bins=/MANIFEST:EMBED");
    println!("cargo:rustc-link-arg-bins=/MANIFESTINPUT:{root}\\native\\windows\\Cuebar.manifest");
}

/// The Windows code is written for Clang, so use it unless the environment names a compiler.
fn build_windows<'a>(variable: &str, build: &'a mut cc::Build) -> &'a mut cc::Build {
    println!("cargo:rerun-if-env-changed={variable}");
    if env::var_os(variable).is_none() {
        build.compiler("clang-cl");
    }
    build
}
