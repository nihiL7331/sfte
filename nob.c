/*
    This file is the main (and only) build file for sfte.
    It's responsible for building the amalgamation (sfte.h) file,
    installing the binary and, obviously, compiling the project.

    TODO:
    Add support for other/custom backends.
*/

#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#define NOB_IMPLEMENTATION
#include "nob.h"

#ifndef CC
#define CC "clang"
#endif  // !defined(CC)

typedef enum {
    BUILD_DEV,
    BUILD_RELEASE,
} build_type;

typedef enum {
    BACKEND_WAYLAND,
    BACKEND_X11,
    BACKEND_BOTH,
    BACKEND_NONE,
} backend_type;

static const char *inlined_files[128];
static size_t inlined_files_cnt = 0;

static uint8_t is_inlined(const char *path) {
    for (size_t i = 0; i < inlined_files_cnt; ++i)
        if (strcmp(inlined_files[i], path) == 0) return 1;
    return 0;
}

static void mark_as_inlined(const char *path) {
    if (inlined_files_cnt < 128) inlined_files[inlined_files_cnt++] = path;
}

static const char *get_cc(void) {
    const char *cc = getenv("CC");
    return cc && *cc ? cc : CC;
}

static void append_backend_defs(Nob_Cmd *cmd, backend_type backend) {
#define _APPEND_BACKEND_DEFS(wayland, x11)                                                         \
    nob_cmd_append(cmd, "-DSFTE_WAYLAND=" #wayland, "-DSFTE_X11=" #x11);

    switch (backend) {
    case BACKEND_WAYLAND: _APPEND_BACKEND_DEFS(1, 0); break;
    case BACKEND_X11: _APPEND_BACKEND_DEFS(0, 1); break;
    case BACKEND_BOTH: _APPEND_BACKEND_DEFS(1, 1); break;
    case BACKEND_NONE: _APPEND_BACKEND_DEFS(0, 0); break;
    }

#undef _APPEND_BACKEND_DEFS
}

static int gen_wl_headers(void) {
    Nob_Cmd cmd = {0};

    nob_cmd_append(&cmd, "wayland-scanner", "client-header", "vendor/xdg-shell.xml",
                   "vendor/xdg-shell.h");
    if (!nob_cmd_run_sync(cmd)) return EXIT_FAILURE;
    cmd.count = 0;

    nob_cmd_append(&cmd, "wayland-scanner", "private-code", "vendor/xdg-shell.xml",
                   "vendor/xdg-shell.c");
    if (!nob_cmd_run_sync(cmd)) return EXIT_FAILURE;

    return EXIT_SUCCESS;
}

static int compile(build_type build, backend_type backend) {
    Nob_Cmd cmd = {0};

    uint8_t is_wayland = (backend == BACKEND_WAYLAND || backend == BACKEND_BOTH);
    uint8_t is_x11 = (backend == BACKEND_X11 || backend == BACKEND_BOTH);

    if (is_wayland && build == BUILD_DEV && gen_wl_headers() == EXIT_FAILURE) return EXIT_FAILURE;

    if (nob_file_exists("config.c") <= 0) {
        nob_log(NOB_INFO, "config.c not found, generating from config.def.c");
        if (!nob_copy_file("config.def.c", "config.c")) return EXIT_FAILURE;
    }

    nob_cmd_append(&cmd, get_cc(), "-Wall", "-Wextra", "-march=native", "-I.", "config.c", "-o",
                   "sfte", "-lrt", "-lm", "-D_GNU_SOURCE", "-lutil", "-std=c11");
    append_backend_defs(&cmd, backend);

    if (is_wayland) nob_cmd_append(&cmd, "-lwayland-client");
    if (is_x11) nob_cmd_append(&cmd, "-lxkbcommon-x11", "-lxcb-xkb", "-lxcb");
    if (is_wayland || is_x11) nob_cmd_append(&cmd, "-lxkbcommon");

    if (build == BUILD_DEV)
        nob_cmd_append(&cmd, "-DSFTE_DEV_ENV", "-O0", "-g", "-fno-omit-frame-pointer",
                       "-fsanitize=address");
    else
        nob_cmd_append(&cmd, "-O3", "-flto=auto");

    if (!nob_cmd_run_sync(cmd)) return EXIT_FAILURE;

    return EXIT_SUCCESS;
}

static int install_target(void) {
    const char *prefix = getenv("PREFIX");
    Nob_String_Builder bin = {0};
    Nob_String_Builder desktop = {0};
    Nob_String_Builder icon = {0};

    if (prefix) {
        nob_sb_append_cstr(&bin, prefix);
        nob_sb_append_cstr(&bin, "/bin");
        nob_sb_append_cstr(&desktop, prefix);
        nob_sb_append_cstr(&desktop, "/share/applications");
        nob_sb_append_cstr(&icon, prefix);
        nob_sb_append_cstr(&icon, "/share/icons/hicolor/scalable/apps");
    } else {
        if (geteuid() == 0) {  // sudo
            nob_sb_append_cstr(&bin, "/usr/local/bin");
            nob_sb_append_cstr(&desktop, "/usr/local/share/applications");
            nob_sb_append_cstr(&icon, "/usr/local/share/icons/hicolor/scalable/apps");
        } else {
            const char *home = getenv("HOME");
            if (!home) {
                nob_log(NOB_ERROR, "HOME environment variable not set.");
                return EXIT_FAILURE;
            }
            nob_sb_append_cstr(&bin, home);
            nob_sb_append_cstr(&bin, "/.local/bin");
            nob_sb_append_cstr(&desktop, home);
            nob_sb_append_cstr(&desktop, "/.local/share/applications");
            nob_sb_append_cstr(&icon, home);
            nob_sb_append_cstr(&icon, "/.local/share/icons/hicolor/scalable/apps");
        }
    }

    nob_sb_append_null(&bin);
    nob_sb_append_null(&desktop);
    nob_sb_append_null(&icon);

    if (!nob_mkdir_if_not_exists(bin.items)) return EXIT_FAILURE;
    if (!nob_mkdir_if_not_exists(desktop.items)) return EXIT_FAILURE;
    if (!nob_mkdir_if_not_exists(icon.items)) return EXIT_FAILURE;

    const char *bin_path = nob_temp_sprintf("%s/sfte", bin.items);
    remove(bin_path);  // Unlink the binary before replacing
    if (!nob_copy_file("sfte", bin_path)) return EXIT_FAILURE;

    const char *desktop_content = "[Desktop Entry]\n"
                                  "Type=Application\n"
                                  "Name=sfte\n"
                                  "GenericName=Terminal Emulator\n"
                                  "Comment=single-file terminal emulator\n"
                                  "Exec=sfte\n"
                                  "Icon=sfte\n"
                                  "Terminal=false\n"
                                  "Categories=System;TerminalEmulator;Utility;\n"
                                  "StartupNotify=true\n";
    const char *desktop_path = nob_temp_sprintf("%s/sfte.desktop", desktop.items);
    if (!nob_write_entire_file(desktop_path, desktop_content, strlen(desktop_content)))
        return EXIT_FAILURE;

    const char *icon_content = "<?xml version='1.0' encoding='UTF-8' ?>\n"
                               "<svg version='1.1' width='32' height='32' "
                               "xmlns='http://www.w3.org/2000/svg' shape-rendering='crispEdges'>\n"
                               "<rect x='1' y='2' width='30' height='1' fill='#FFFFFF' />\n"
                               "<rect x='0' y='3' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='1' y='3' width='1' height='1' fill='#595652' />\n"
                               "<rect x='2' y='3' width='28' height='1' fill='#000000' />\n"
                               "<rect x='30' y='3' width='1' height='1' fill='#595652' />\n"
                               "<rect x='31' y='3' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='0' y='4' width='1' height='24' fill='#9BADB7' />\n"
                               "<rect x='1' y='4' width='2' height='1' fill='#000000' />\n"
                               "<rect x='3' y='4' width='26' height='2' fill='#222034' />\n"
                               "<rect x='29' y='4' width='2' height='1' fill='#000000' />\n"
                               "<rect x='31' y='4' width='1' height='24' fill='#9BADB7' />\n"
                               "<rect x='1' y='5' width='1' height='23' fill='#000000' />\n"
                               "<rect x='2' y='5' width='1' height='21' fill='#222034' />\n"
                               "<rect x='29' y='5' width='1' height='21' fill='#222034' />\n"
                               "<rect x='30' y='5' width='1' height='23' fill='#000000' />\n"
                               "<rect x='3' y='6' width='3' height='1' fill='#222034' />\n"
                               "<rect x='6' y='6' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='7' y='6' width='22' height='1' fill='#222034' />\n"
                               "<rect x='3' y='7' width='2' height='1' fill='#222034' />\n"
                               "<rect x='5' y='7' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='6' y='7' width='3' height='1' fill='#FFFFFF' />\n"
                               "<rect x='9' y='7' width='4' height='1' fill='#222034' />\n"
                               "<rect x='13' y='7' width='1' height='7' fill='#FFFFFF' />\n"
                               "<rect x='14' y='7' width='15' height='6' fill='#222034' />\n"
                               "<rect x='3' y='8' width='1' height='19' fill='#222034' />\n"
                               "<rect x='4' y='8' width='1' height='2' fill='#FFFFFF' />\n"
                               "<rect x='5' y='8' width='1' height='1' fill='#000000' />\n"
                               "<rect x='6' y='8' width='1' height='2' fill='#9BADB7' />\n"
                               "<rect x='7' y='8' width='2' height='1' fill='#000000' />\n"
                               "<rect x='9' y='8' width='3' height='1' fill='#222034' />\n"
                               "<rect x='12' y='8' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='5' y='9' width='1' height='1' fill='#222034' />\n"
                               "<rect x='7' y='9' width='4' height='1' fill='#222034' />\n"
                               "<rect x='11' y='9' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='12' y='9' width='1' height='1' fill='#000000' />\n"
                               "<rect x='4' y='10' width='1' height='1' fill='#000000' />\n"
                               "<rect x='5' y='10' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='6' y='10' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='7' y='10' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='8' y='10' width='3' height='1' fill='#222034' />\n"
                               "<rect x='11' y='10' width='1' height='1' fill='#000000' />\n"
                               "<rect x='12' y='10' width='1' height='3' fill='#222034' />\n"
                               "<rect x='4' y='11' width='1' height='2' fill='#222034' />\n"
                               "<rect x='5' y='11' width='1' height='1' fill='#000000' />\n"
                               "<rect x='6' y='11' width='1' height='2' fill='#9BADB7' />\n"
                               "<rect x='7' y='11' width='1' height='1' fill='#000000' />\n"
                               "<rect x='8' y='11' width='1' height='2' fill='#FFFFFF' />\n"
                               "<rect x='9' y='11' width='3' height='2' fill='#222034' />\n"
                               "<rect x='5' y='12' width='1' height='1' fill='#222034' />\n"
                               "<rect x='7' y='12' width='1' height='1' fill='#222034' />\n"
                               "<rect x='4' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='5' y='13' width='2' height='1' fill='#FFFFFF' />\n"
                               "<rect x='7' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='8' y='13' width='1' height='1' fill='#000000' />\n"
                               "<rect x='9' y='13' width='2' height='14' fill='#222034' />\n"
                               "<rect x='11' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='12' y='13' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='14' y='13' width='1' height='1' fill='#FFFFFF' />\n"
                               "<rect x='15' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='16' y='13' width='2' height='14' fill='#222034' />\n"
                               "<rect x='18' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='19' y='13' width='3' height='1' fill='#FFFFFF' />\n"
                               "<rect x='22' y='13' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='23' y='13' width='6' height='14' fill='#222034' />\n"
                               "<rect x='4' y='14' width='2' height='1' fill='#000000' />\n"
                               "<rect x='6' y='14' width='1' height='1' fill='#9BADB7' />\n"
                               "<rect x='7' y='14' width='1' height='1' fill='#000000' />\n"
                               "<rect x='8' y='14' width='1' height='13' fill='#222034' />\n"
                               "<rect x='11' y='14' width='5' height='1' fill='#000000' />\n"
                               "<rect x='18' y='14' width='5' height='1' fill='#000000' />\n"
                               "<rect x='4' y='15' width='2' height='12' fill='#222034' />\n"
                               "<rect x='6' y='15' width='1' height='1' fill='#000000' />\n"
                               "<rect x='7' y='15' width='1' height='12' fill='#222034' />\n"
                               "<rect x='11' y='15' width='5' height='12' fill='#222034' />\n"
                               "<rect x='18' y='15' width='5' height='12' fill='#222034' />\n"
                               "<rect x='6' y='16' width='1' height='11' fill='#222034' />\n"
                               "<rect x='2' y='26' width='1' height='3' fill='#000000' />\n"
                               "<rect x='29' y='26' width='1' height='3' fill='#000000' />\n"
                               "<rect x='3' y='27' width='26' height='2' fill='#000000' />\n"
                               "<rect x='0' y='28' width='1' height='1' fill='#847E87' />\n"
                               "<rect x='1' y='28' width='1' height='1' fill='#696A6A' />\n"
                               "<rect x='30' y='28' width='1' height='1' fill='#696A6A' />\n"
                               "<rect x='31' y='28' width='1' height='1' fill='#847E87' />\n"
                               "<rect x='1' y='29' width='30' height='1' fill='#847E87' />\n"
                               "</svg>\n";
    const char *icon_path = nob_temp_sprintf("%s/sfte.svg", icon.items);
    if (!nob_write_entire_file(icon_path, icon_content, strlen(icon_content))) return EXIT_FAILURE;

    nob_log(NOB_INFO, "Installation complete.");
    if (geteuid() != 0 && !prefix) nob_log(NOB_WARNING, "Ensure %s is in your $PATH.", bin.items);

    return EXIT_SUCCESS;
}

static int append_amalgamated_file(const char *file_path, Nob_String_Builder *out) {
    Nob_String_Builder file_buf = {0};
    if (!nob_read_entire_file(file_path, &file_buf)) {
        nob_log(NOB_ERROR, "failed to read file for amalgamation: %s", file_path);
        return EXIT_FAILURE;
    }

    Nob_String_View sv = nob_sv_from_parts(file_buf.items, file_buf.count);
    Nob_String_View inc_pre = nob_sv_from_cstr("#include \"");
    Nob_String_View inc_suf = nob_sv_from_cstr("\"");

    while (sv.count) {
        Nob_String_View line = nob_sv_chop_by_delim(&sv, '\n');
        Nob_String_View trimmed = nob_sv_trim(line);

        // NOTE: make sure there's no comments at the end of includes since it would
        // break this logic
        if (nob_sv_starts_with(trimmed, inc_pre) && nob_sv_ends_with(trimmed, inc_suf)) {
            Nob_String_View path_sv = trimmed;
            nob_sv_chop_prefix(&path_sv, inc_pre);
            nob_sv_chop_suffix(&path_sv, inc_suf);

            // inline 'vendor/' and 'src/'
            if (nob_sv_starts_with(path_sv, nob_sv_from_cstr("vendor/")) ||
                nob_sv_starts_with(path_sv, nob_sv_from_cstr("src/"))) {
                const char *rel_path = nob_temp_sprintf("%.*s", (int)path_sv.count, path_sv.data);

                // if was already inlined, skip
                if (nob_sv_starts_with(path_sv, nob_sv_from_cstr("src/"))) {
                    if (is_inlined(rel_path)) continue;
                    mark_as_inlined(rel_path);
                }

                nob_sb_append_cstr(
                    out,
                    nob_temp_sprintf(
                        "/*=== %s =========================================================*/\n",
                        rel_path));

                if (append_amalgamated_file(rel_path, out) == EXIT_FAILURE) {
                    nob_sb_free(file_buf);
                    return EXIT_FAILURE;
                }

                nob_sb_append_cstr(out, "\n");
                continue;
            }
        }

        nob_sb_append_buf(out, line.data, line.count);
        nob_sb_append_cstr(out, "\n");
    }

    nob_sb_free(file_buf);
    return EXIT_SUCCESS;
}
static int build_amalgamation(const char *input_path, const char *output_path) {
    Nob_String_Builder out = {0};

    inlined_files_cnt = 0;

    nob_sb_append_cstr(&out, "/*\n");
    nob_sb_append_cstr(&out, " * AMALGAMATED RELEASE BUILD - EDIT src/ FILES FOR REPO CHANGES\n");
    nob_sb_append_cstr(&out, " */\n\n");

    if (append_amalgamated_file(input_path, &out) == EXIT_FAILURE) {
        nob_sb_free(out);
        return EXIT_FAILURE;
    }

    nob_log(NOB_INFO, "generating amalgamation to %s", output_path);
    int ok = nob_write_entire_file(output_path, out.items, out.count);
    nob_sb_free(out);

    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int run_tests(backend_type backend) {
    Nob_File_Paths files = {0};
    Nob_Cmd cmd = {0};
    int status = EXIT_FAILURE;
    size_t tests_run = 0;

    if (!nob_read_entire_dir("tests", &files)) goto cleanup;
    if (!nob_mkdir_if_not_exists("tests/bin")) goto cleanup;

    for (size_t i = 0; i < files.count; ++i) {
        Nob_String_View name = nob_sv_from_cstr(files.items[i]);
        if (!nob_sv_starts_with(name, nob_sv_from_cstr("test_")) ||
            !nob_sv_ends_with_cstr(name, ".c"))
            continue;

        const char *src = nob_temp_sprintf("tests/%s", files.items[i]);
        const char *bin = nob_temp_sprintf("tests/bin/%.*s", (int)(name.count - 2), name.data);
        nob_cmd_append(&cmd, get_cc(), "-std=c11", "-D_GNU_SOURCE", "-I.", src, "-o", bin, "-lm");
        append_backend_defs(&cmd, backend);
        if (!nob_cmd_run_sync(cmd)) goto cleanup;
        cmd.count = 0;

        nob_cmd_append(&cmd, bin);
        if (!nob_cmd_run_sync(cmd)) goto cleanup;
        cmd.count = 0;
        ++tests_run;
    }

    if (tests_run == 0) {
        nob_log(NOB_ERROR, "No test_*.c files found in tests/");
        goto cleanup;
    }
    status = EXIT_SUCCESS;

cleanup:
    nob_da_free(cmd);
    nob_da_free(files);
    return status;
}

static int get_backends(int argc, char **argv, backend_type *out_comp, backend_type *out_test) {
    if (argc == 0) {
        *out_comp = BACKEND_WAYLAND, *out_test = BACKEND_NONE;
        return EXIT_SUCCESS;
    } else {
        const char *be_str = nob_shift_args(&argc, &argv);

        if (!strcmp(be_str, "wayland")) {
            *out_comp = BACKEND_WAYLAND, *out_test = BACKEND_WAYLAND;
            return EXIT_SUCCESS;
        } else if (!strcmp(be_str, "x11")) {
            *out_comp = BACKEND_X11, *out_test = BACKEND_X11;
            return EXIT_SUCCESS;
        } else if (!strcmp(be_str, "both")) {
            *out_comp = BACKEND_BOTH, *out_test = BACKEND_BOTH;
            return EXIT_SUCCESS;
        } else if (!strcmp(be_str, "none")) {
            *out_comp = BACKEND_NONE, *out_test = BACKEND_NONE;
            return EXIT_SUCCESS;
        }
    }

    return EXIT_FAILURE;
}

static void print_usage(const char *program) {
    nob_log(
        NOB_INFO,
        "usage: %s <mode> [backend]\n"
        "\t- mode=install:    compiles from 'sfte.h' and installs the app on the system.\n"
        "\t- mode=build:      compiles from 'sfte.h' without installation.\n"
        "\t- mode=dev:        compiles from 'sfte_dev.h' without installation.\n"
        "\t- mode=amalgamate: buils the amalgamation file from `sfte_dev.h` and `src/` files.\n"
        "\t- mode=test:       compiles and runs the standalone tests.\n\n"
        "\t- backend=wayland: compiles or runs tests targetting Wayland (default for compilation)\n"
        "\t- backend=x11:     compiles or runs tests targetting X11\n"
        "\t- backend=both:    compiles or runs tests targetting both Wayland and X11\n"
        "\t- backend=none:    compiles or runs tests targetting neither of built-in backends.\n"
        "\t                   Use for custom backends. (default for tests)\n",
        program);
}

int main(int argc, char **argv) {
    NOB_GO_REBUILD_URSELF(argc, argv);

    const char *program = nob_shift_args(&argc, &argv);
    if (argc == 0 || argc > 3) {
        print_usage(program);
        return EXIT_FAILURE;
    }

    const char *mode_str = nob_shift_args(&argc, &argv);

    backend_type be_comp, be_test;
    if (get_backends(argc, argv, &be_comp, &be_test) == EXIT_FAILURE) {
        print_usage(program);
        return EXIT_FAILURE;
    }

    if (!strcmp(mode_str, "install")) {
        if (compile(BUILD_RELEASE, be_comp) == EXIT_FAILURE) return EXIT_FAILURE;
        return install_target();
    } else if (!strcmp(mode_str, "build"))
        return compile(BUILD_RELEASE, be_comp);
    else if (!strcmp(mode_str, "dev"))
        return compile(BUILD_DEV, be_comp);
    else if (!strcmp(mode_str, "test"))
        return run_tests(be_test);
    else if (!strcmp(mode_str, "amalgamate")) {
        if (gen_wl_headers() == EXIT_FAILURE) return EXIT_FAILURE;
        return build_amalgamation("sfte_dev.h", "sfte.h");
    } else {
        print_usage(program);
        return EXIT_FAILURE;
    }
}
