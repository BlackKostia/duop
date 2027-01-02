# Duop — Hybrid Assembly PAL + Freestanding C23 Makefile (compile-time OS & ARCH selection)

OS      ?= linux
ARCH    ?= x86_64
JOBS    ?= $(shell nproc 2>/dev/null || echo 4)
MEMCHECK ?= 0
TARGET  ?= duop
BUILD   := build
VERSION := $(strip $(shell cat VERSION))
PAL_INC := include/os/$(OS)/$(ARCH)

AS      := as
LD      := ld
CC      := gcc
CTARGET :=
# Packages build with `make release WERROR=`: a warning a newer compiler invents must not stop an installation
WERROR  := -Werror
ifeq ($(ARCH),aarch64)
AS      := aarch64-linux-gnu-as
LD      := aarch64-linux-gnu-ld
CC      := clang
CTARGET := --target=aarch64-linux-gnu -mno-outline-atomics -Wno-unused-command-line-argument
endif

ifneq ($(ARCH),x86_64)
BUILD   := build_$(ARCH)
endif

ifeq ($(MEMCHECK),1)
TARGET  := duop_memcheck
BUILD   := build_mc
endif

ASFLAGS := -I $(PAL_INC) -I include -I $(BUILD) -g --strip-local-absolute
# A static position-independent ELF: the kernel loads it at a random address and pal_start.s relocates it; no interpreter, no libraries.
# The pointers that need relocating are read-only after the start (RELRO). -z text refuses relocations in code.
LDHARD  := -z noexecstack --gc-sections -pie --no-dynamic-linker -z relro -z text --hash-style=gnu
PIE     := -fpie
ifeq ($(MEMCHECK),1)
# the leak report names callers by their link-time address
LDHARD  := -z noexecstack --gc-sections
PIE     := -fno-pic -fno-pie
endif
LDFLAGS := $(LDHARD)
# Freestanding C23 (docs/HYBRID_PORTABILITY_PLAN.md "ABI-прапорці збірки"); no libc, no CET/unwind tables
CFLAGS  := $(CTARGET) -std=gnu2x -Os -ffreestanding $(PIE) \
	-fcf-protection=none -fstack-protector-strong -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-ident \
	-funsigned-char -fno-strict-aliasing -fno-common -ffunction-sections -fdata-sections \
	-g -Wall -Wextra $(WERROR) -Wframe-larger-than=4608 -I include -I $(BUILD)
ifneq ($(ARCH),aarch64)
CFLAGS  += -fno-stack-clash-protection
endif

ifeq ($(MEMCHECK),1)
ASFLAGS += --defsym MEMCHECK=1
CFLAGS  += -DMEMCHECK=1
endif

VER_INC := $(BUILD)/version.inc

# Legacy non-PAL assembly list (empty: 100% of core/tui/fs/ui/app is freestanding C23; assembly is PAL-only under src/os/)
SRCS :=

# Freestanding C23 modules (docs/HYBRID_PORTABILITY_PLAN.md); migrated leaf-first from the .s list above
C_SRCS := \
	src/core/utf8.c \
	src/core/edit_text.c \
	src/core/edit_find.c \
	src/core/regex.c \
	src/core/regex_parse.c \
	src/core/regex_class.c \
	src/core/hash.c \
	src/core/hash_xxh.c \
	src/core/hash_crc64.c \
	src/core/crypto_sha1.c \
	src/core/hash_sha512.c \
	src/core/ed25519.c \
	src/core/aes.c \
	src/core/secret.c \
	src/fs/arc_crypt.c \
	src/ui/password_dialog.c \
	src/app/app_secret.c \
	src/app/cli_password.c \
	src/core/string.c \
	src/core/string_path.c \
	src/core/string_format.c \
	src/core/string_datetime.c \
	src/core/memory.c \
	src/core/oop_rt.c \
	src/core/tmpfile.c \
	src/core/hash_file.c \
	src/core/config.c \
	src/core/config_parse.c \
	src/core/config_diag.c \
	src/core/keymap.c \
	src/core/tz_local.c \
	src/core/config_load.c \
	src/core/config_expand.c \
	src/core/syscall.c \
	src/core/try_rt.c \
	src/core/mem_prims.c \
	src/core/memcheck.c \
	src/fs/inflate.c \
	src/fs/inflate_stream.c \
	src/fs/gzip_dec.c \
	src/fs/bzip2_dec.c \
	src/fs/lzma_dec.c \
	src/fs/lzma2_dec.c \
	src/fs/xz_filter.c \
	src/fs/lzma_alone.c \
	src/fs/xz_dec.c \
	src/fs/tar_write.c \
	src/fs/zip_write.c \
	src/fs/arc_pack.c \
	src/fs/arc_pack_out.c \
	src/fs/arc_pack_sel.c \
	src/fs/arc_edit.c \
	src/fs/deflate.c \
	src/fs/deflate_huff.c \
	src/fs/huff_len.c \
	src/fs/zstd_fse.c \
	src/fs/zstd_huf.c \
	src/fs/zstd_seq.c \
	src/fs/zstd_dec.c \
	src/fs/zstd_enc.c \
	src/fs/zstd_enc_match.c \
	src/fs/zstd_enc_fse.c \
	src/fs/zstd_enc_lit.c \
	src/fs/zstd_enc_seq.c \
	src/fs/arc_index.c \
	src/fs/arc_tar.c \
	src/fs/arc_oci.c \
	src/fs/arc_iso_name.c \
	src/fs/arc_iso_rr.c \
	src/fs/arc_iso.c \
	src/fs/arc_7z_hdr.c \
	src/fs/arc_7z_dec.c \
	src/fs/arc_7z_key.c \
	src/fs/arc_7z.c \
	src/fs/arc_ar.c \
	src/fs/arc_cpio_hdr.c \
	src/fs/arc_cpio.c \
	src/fs/arc_unwrap.c \
	src/fs/arc_rpm.c \
	src/fs/arc_zip.c \
	src/fs/arc_source.c \
	src/fs/arc_cache.c \
	src/fs/arc_points.c \
	src/fs/arc_open_index.c \
	src/fs/arc_detect.c \
	src/fs/arc_extract.c \
	src/fs/arc_path.c \
	src/fs/arc_unpack_item.c \
	src/fs/arc_unpack.c \
	src/fs/arc_task.c \
	src/fs/arc_limits.c \
	src/fs/arc_open_task.c \
	src/fs/arc_open_bg.c \
	src/fs/arc_temp.c \
	src/fs/arc_flow.c \
	src/fs/arc_preview.c \
	src/fs/isolate.c \
	src/fs/arc_job.c \
	src/fs/arc_box.c \
	src/fs/isolate_view.c \
	src/tui/theme.c \
	src/tui/kbd_map.c \
	src/tui/kbd_layout.c \
	src/tui/keymap_load.c \
	src/tui/data_dirs.c \
	src/tui/screen_rect.c \
	src/tui/term_caps.c \
	src/tui/input.c \
	src/tui/input_parse.c \
	src/tui/input_seq.c \
	src/tui/i18n_env.c \
	src/tui/i18n_pack.c \
	src/tui/i18n_keys.c \
	src/tui/screen.c \
	src/tui/screen_buffer.c \
	src/tui/screen_text.c \
	src/fs/img_bmp.c \
	src/fs/img_tga.c \
	src/fs/img_pnm.c \
	src/fs/img_gif.c \
	src/fs/img_png.c \
	src/fs/img_jpeg.c \
	src/fs/img_kitty.c \
	src/fs/img_quant.c \
	src/fs/img_sixel.c \
	src/fs/dir_diff.c \
	src/fs/name_index.c \
	src/fs/dir_search_match.c \
	src/fs/dir_search.c \
	src/fs/dir_search_list.c \
	src/fs/dir_fuzzy.c \
	src/fs/dir_fuzzy_walk.c \
	src/fs/fs_write.c \
	src/fs/du_links.c \
	src/fs/du_cache.c \
	src/fs/du_parallel.c \
	src/fs/disk_usage.c \
	src/fs/trash_info.c \
	src/fs/trash_dirs.c \
	src/fs/trash_undo.c \
	src/fs/undo_log.c \
	src/fs/edit_file.c \
	src/fs/undo_run.c \
	src/fs/nav_state.c \
	src/fs/nav_persist.c \
	src/fs/git_trust.c \
	src/fs/dir_watch.c \
	src/fs/file_ops_overwrite.c \
	src/fs/pkg_fetch.c \
	src/fs/dir_cache.c \
	src/fs/git_status.c \
	src/fs/preview_io.c \
	src/fs/preview_helper.c \
	src/fs/preview_elf.c \
	src/fs/img_core.c \
	src/fs/dir_sort.c \
	src/fs/dir_sort_radix.c \
	src/fs/dir_model_stat.c \
	src/fs/dir_model_select.c \
	src/fs/dir_model.c \
	src/fs/dir_model_filter.c \
	src/fs/dir_model_load.c \
	src/fs/dir_model_stream.c \
	src/fs/file_ops.c \
	src/fs/file_ops_copy.c \
	src/fs/copy_meta.c \
	src/fs/copy_links.c \
	src/fs/move_copied.c \
	src/fs/move_merge.c \
	src/fs/file_verify.c \
	src/fs/seu_guard.c \
	src/fs/file_ops_delete.c \
	src/fs/task.c \
	src/fs/task_worker.c \
	src/fs/task_queue.c \
	src/fs/drop_stack.c \
	src/fs/drop_stack_pane.c \
	src/fs/ops_log.c \
	src/fs/task_control.c \
	src/fs/task_lane.c \
	src/fs/task_page.c \
	src/fs/task_keep.c \
	src/fs/logout_kills.c \
	src/fs/task_claim.c \
	src/fs/task_conflict.c \
	src/fs/pkg_verify.c \
	src/fs/pkg_registry.c \
	src/fs/pkg_regsync.c \
	src/fs/archive_vfs.c \
	src/fs/pkg_archive.c \
	src/fs/pkg_unpack.c \
	src/fs/pkg_manager.c \
	src/fs/pkg_cli.c \
	src/fs/pkg_actions.c \
	src/fs/pkg_vfs.c \
	src/fs/pkg_vfs_pane.c \
	src/fs/pkg_vfs_job.c \
	src/fs/sftp_proto.c \
	src/fs/sftp_uri.c \
	src/fs/sftp_conn.c \
	src/fs/sftp_main.c \
	src/fs/sftp_text.c \
	src/fs/sftp_login.c \
	src/fs/sftp_client.c \
	src/fs/sftp_xfer.c \
	src/fs/sftp_side.c \
	src/fs/sftp_file.c \
	src/fs/sftp_part.c \
	src/fs/sftp_save.c \
	src/fs/sftp_tree.c \
	src/fs/sftp_task.c \
	src/fs/vfs_call.c \
	src/fs/vfs_file.c \
	src/fs/vfs_task.c \
	src/fs/task_root.c \
	src/fs/task_root_main.c \
	src/fs/sync_plan.c \
	src/fs/sync_compare.c \
	src/fs/sync_run.c \
	src/fs/pkg_popup.c \
	src/fs/pkg_preview.c \
	src/ui/status_bar.c \
	src/ui/popup_osc52.c \
	src/ui/term_keys.c \
	src/ui/term_pane_input.c \
	src/ui/preview_pane_mouse.c \
	src/ui/header_bar_git.c \
	src/ui/file_pane_layout.c \
	src/ui/syntax.c \
	src/ui/elf_inspect.c \
	src/ui/dialogs_input_keys.c \
	src/ui/git_render.c \
	src/ui/du_render.c \
	src/ui/img_overlay.c \
	src/ui/img_preview.c \
	src/ui/img_quad.c \
	src/ui/img_braille.c \
	src/ui/img_preview_api.c \
	src/ui/viewer_scrollbar.c \
	src/ui/viewer_zoom.c \
	src/ui/viewer_zoom_rect.c \
	src/ui/dialog.c \
	src/ui/dialog_confirm.c \
	src/ui/dialog_input.c \
	src/ui/conflict_dialog.c \
	src/ui/quit_dialog.c \
	src/ui/attr_dialogs.c \
	src/ui/info_dialog.c \
	src/ui/view_as_dialog.c \
	src/ui/pack_dialog.c \
	src/ui/bookmark_dlg.c \
	src/ui/search_dialog.c \
	src/ui/fuzzy_dialog.c \
	src/ui/user_menu_dlg.c \
	src/ui/bulk_rename.c \
	src/ui/progress_dialog.c \
	src/ui/du_progress_dlg.c \
	src/ui/dialog_help.c \
	src/ui/pkg_dialog.c \
	src/ui/viewer_pixels.c \
	src/ui/viewer_image.c \
	src/ui/hex_edit.c \
	src/ui/viewer_sideways.c \
	src/ui/viewer_wrap.c \
	src/ui/viewer_dialog.c \
	src/ui/viewer_follow.c \
	src/ui/viewer_filter.c \
	src/ui/viewer_unpack.c \
	src/ui/log_level.c \
	src/ui/edit_dialog.c \
	src/ui/edit_move.c \
	src/ui/edit_type.c \
	src/ui/edit_prompt.c \
	src/ui/edit_draw.c \
	src/ui/diff_dialog.c \
	src/fs/text_diff.c \
	src/fs/text_diff_file.c \
	src/app/app_diff.c \
	src/fs/proc_locks.c \
	src/fs/proc_locks_job.c \
	src/fs/proc_stray.c \
	src/fs/proc_find.c \
	src/ui/locks_dialog.c \
	src/ui/sync_dialog.c \
	src/app/app_locks.c \
	src/ui/viewer_dialog_render.c \
	src/ui/preview_mode.c \
	src/ui/preview_pane.c \
	src/ui/preview_pane_render.c \
	src/ui/term_pane.c \
	src/ui/function_bar.c \
	src/ui/header_bar.c \
	src/ui/file_pane_tabs.c \
	src/ui/file_pane_keys.c \
	src/ui/file_pane_mouse.c \
	src/ui/popup_menu.c \
	src/ui/file_pane_rows.c \
	src/ui/file_pane_render.c \
	src/ui/file_pane.c \
	src/app/app_choosedir.c \
	src/app/app_start.c \
	src/app/app_arc.c \
	src/app/app_arc_cmds.c \
	src/app/app_arc_open.c \
	src/app/app_arc_edit.c \
	src/app/app_pack_cmds.c \
	src/app/app_stack.c \
	src/app/app_stack_task.c \
	src/app/app_view.c \
	src/app/app_toggles.c \
	src/app/app_du.c \
	src/app/app_cmdline.c \
	src/app/app_task.c \
	src/app/app_task_queue.c \
	src/app/app_task_lane.c \
	src/app/app_keep.c \
	src/app/app_keep_view.c \
	src/app/app_trash.c \
	src/app/app_search.c \
	src/app/app_undo.c \
	src/app/app_edit.c \
	src/app/app_menu.c \
	src/app/app_quick.c \
	src/app/app_tabs.c \
	src/app/app_pane_cmds.c \
	src/app/app_open.c \
	src/app/app_pin.c \
	src/app/app_vfs.c \
	src/app/app_remote.c \
	src/app/app_root.c \
	src/app/app_sync.c \
	src/app/app_remote_edit.c \
	src/app/app_cmds.c \
	src/app/app_attr.c \
	src/app/app_ext.c \
	src/app/app_close_dialog.c \
	src/app/app_layout.c \
	src/app/app_keys.c \
	src/app/app_events.c \
	src/app/app_loop.c \
	src/app/app.c \
	src/app/cli_args.c \
	src/app/cli_arc.c \
	src/app/cli_config.c \
	src/app/cli_ssh.c \
	src/app/cli_ssh_proc.c \
	src/app/cli_ssh_bin.c \
	src/app/license.c \
	src/app/main.c \
	src/fs/file_ops_read.c

PAL_SRCS := \
	src/os/$(OS)/$(ARCH)/pal_os.s \
	src/os/$(OS)/$(ARCH)/pal_fault.s \
	src/os/$(OS)/$(ARCH)/pal_uring.s \
	src/os/$(OS)/$(ARCH)/pal_simd.s \
	src/os/$(OS)/$(ARCH)/pal_crc.s \
	src/os/$(OS)/$(ARCH)/pal_pty.s \
	src/os/$(OS)/$(ARCH)/pal_thread.s \
	src/os/$(OS)/$(ARCH)/pal_du.s \
	src/os/$(OS)/$(ARCH)/pal_time.s \
	src/os/$(OS)/$(ARCH)/pal_file.s \
	src/os/$(OS)/$(ARCH)/pal_sys_fd.s \
	src/os/$(OS)/$(ARCH)/pal_sys_path.s \
	src/os/$(OS)/$(ARCH)/pal_sys_proc.s \
	src/os/$(OS)/$(ARCH)/pal_sys_mem.s \
	src/os/$(OS)/$(ARCH)/pal_sandbox.s

# Process entry (_start -> duop_main -> os_exit) for full, headless, and PAL selftest builds
PAL_START_SRCS := \
	src/os/$(OS)/$(ARCH)/pal_start.s

# C generated at build time into $(BUILD) (tools/gen_i18n.py: the English table + key names from src/tui/i18n_en.lang)
GEN_OBJS := $(BUILD)/i18n_en.o $(BUILD)/keymaps.o

OBJS := $(patsubst src/%.s,$(BUILD)/%.o,$(SRCS) $(PAL_SRCS) $(PAL_START_SRCS)) $(patsubst src/%.c,$(BUILD)/%.o,$(C_SRCS)) $(GEN_OBJS)
INCS := $(wildcard include/*.inc) $(wildcard $(PAL_INC)/*.inc) $(wildcard $(PAL_INC)/../*.inc)

.PHONY: all release run test test-serial memcheck verify hooks symbols symbols-check clean pal-selftest check-toolchain headless

all: $(TARGET)

# Stripped release build: a clean tree first, then a parallel build (a plain `release: clean $(TARGET)` cannot be run with -j: clean would race the compiler)
release:
	@$(MAKE) --no-print-directory clean
	@$(MAKE) --no-print-directory -j$(JOBS) ASFLAGS="-I $(PAL_INC) -I include -I $(BUILD)" LDFLAGS="-s $(LDHARD)" $(TARGET)

$(TARGET): $(OBJS)
	$(LD) $(LDFLAGS) $(OBJS) -o $@

# Unstripped link of the same objects: the binary-level audits (audit_live_regs.py) need the symbol table
$(BUILD)/duop.sym: $(OBJS)
	$(LD) $(LDHARD) $(OBJS) -o $@

$(VER_INC): VERSION
	@mkdir -p $(BUILD)
	@printf '.macro DUOP_VER_ASCII\n    .ascii "$(VERSION)"\n.endm\n.macro DUOP_VER_ASCIZ\n    .asciz "$(VERSION)"\n.endm\n' > $@

$(BUILD)/version.h: VERSION
	@mkdir -p $(BUILD)
	@printf '#pragma once\n#define DUOP_VERSION "$(VERSION)"\n' > $@

$(BUILD)/%.o: src/%.s $(INCS) $(VER_INC)
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/%.o: src/%.c $(wildcard include/*.h) | $(BUILD)/version.h $(BUILD)/i18n_slots.h $(BUILD)/duop_classes.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# LS_<key> slot indices of LangStrings (i18n_get()->s[LS_cli_usage]), generated from include/types.inc
$(BUILD)/i18n_slots.h: tools/gen_i18n.py include/types.inc include/lang_remote.inc
	@mkdir -p $(BUILD)
	python3 tools/gen_i18n.py --out-slots $@

# C structs of the assembler's classes and .struct layouts (tools/gen_abi.py; hand-written duop_*.h structs are skipped)
$(BUILD)/duop_classes.h: tools/gen_abi.py include/classes.inc include/dialogs_ext.inc include/types.inc include/lang_remote.inc include/types_core.inc include/pal.inc include/config.inc include/oop.inc $(wildcard include/duop_*.h)
	@mkdir -p $(BUILD)
	python3 tools/gen_abi.py --out $@

$(BUILD)/i18n_en.c: tools/gen_i18n.py src/tui/i18n_en.lang include/types.inc include/lang_remote.inc
	@mkdir -p $(BUILD)
	python3 tools/gen_i18n.py --out $@

$(BUILD)/i18n_en.o: $(BUILD)/i18n_en.c $(wildcard include/*.h) | $(BUILD)/version.h $(BUILD)/i18n_slots.h
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# The *.keymap files as a table of texts, so that one copied binary has its key profiles
$(BUILD)/keymaps.c: tools/gen_keymaps.py $(wildcard keymaps/*.keymap)
	@mkdir -p $(BUILD)
	python3 tools/gen_keymaps.py $@

$(BUILD)/keymaps.o: $(BUILD)/keymaps.c $(wildcard include/*.h)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# Headless build (docs/HYBRID_PORTABILITY_PLAN.md, M1): the command line (--help / --version / --license) without the TUI. It links the PAL,
# pal_start and every portable C module of the selected ARCH, so it runs the C23 layers natively (x86_64) or under qemu-aarch64. Its own
# objects live in $(BUILD)_headless/ so tests that glob $(BUILD)/**/*.o never see a second entry point.
HB            := $(BUILD)_headless
HEADLESS_C    := src/app/main_headless.c
HEADLESS_OBJS := $(patsubst src/%.s,$(HB)/%.o,$(PAL_START_SRCS)) $(patsubst src/%.c,$(HB)/%.o,$(HEADLESS_C)) \
	$(patsubst src/%.s,$(BUILD)/%.o,$(PAL_SRCS)) $(patsubst src/%.c,$(BUILD)/%.o,$(filter-out src/app/main.c,$(C_SRCS))) $(GEN_OBJS)

headless: $(BUILD)/duop_headless

$(BUILD)/duop_headless: $(HEADLESS_OBJS)
	$(LD) $(LDFLAGS) $(HEADLESS_OBJS) -o $@

$(HB)/%.o: src/%.s $(INCS)
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(HB)/%.o: src/%.c $(wildcard include/*.h) | $(BUILD)/version.h $(BUILD)/i18n_slots.h $(BUILD)/duop_classes.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# PAL walking skeleton: C self-test linked with the PAL of the selected ARCH (qemu-aarch64 runs the arm64 one).
# Objects live in build_selftest/<arch>/ so they never leak into the main build/ tree that tests glob.
ST      := build_selftest/$(ARCH)
ST_OBJS := $(patsubst src/%.s,$(ST)/%.o,$(PAL_SRCS) $(PAL_START_SRCS)) $(ST)/pal_selftest/pal_selftest.o $(ST)/pal_selftest/mem.o
SELFTEST := $(ST)/selftest

$(ST)/%.o: src/%.s $(INCS)
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(ST)/pal_selftest/%.o: tools/pal_selftest/%.c include/duop_abi.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(SELFTEST): $(ST_OBJS)
	$(LD) $(LDFLAGS) $(ST_OBJS) -o $@

pal-selftest: $(SELFTEST)
ifeq ($(ARCH),aarch64)
	qemu-aarch64 $(SELFTEST)
else
	$(SELFTEST)
endif

check-toolchain:
	@$(CC) --version | head -1
	@$(AS) --version | head -1
	@$(LD) --version | head -1

run: $(TARGET)
	./$(TARGET)

# The registry of test scripts is the recipe of test-serial (one `python3 tests/test_x.py` line each: hooks and tests/run_smart_tests.py
# recognise those lines); `make test` runs the same scripts in parallel through tests/run_tests.py.
test: $(TARGET)
	python3 tests/run_tests.py

test-serial: $(TARGET)
	python3 tests/test_pal_architecture.py
	python3 tests/test_abi_cross.py
	python3 tests/test_pal_parity.py
	python3 tests/test_pal_selftest.py
	python3 tests/test_aarch64_parity.py
	python3 tests/test_c_utf8.py
	python3 tests/test_c_hash.py
	python3 tests/test_c_crypto.py
	python3 tests/test_c_ed25519.py
	python3 tests/test_c_crc_simd.py
	python3 tests/test_c_inflate_points.py
	python3 tests/test_c_codec_points.py
	python3 tests/test_c_arc_tar_stream.py
	python3 tests/test_c_arc_cache.py
	python3 tests/test_arc_cache_ui.py
	python3 tests/test_c_inflate.py
	python3 tests/test_c_inflate_stream.py
	python3 tests/test_c_gzip_dec.py
	python3 tests/test_c_zstd_dec.py
	python3 tests/test_c_xz_dec.py
	python3 tests/test_c_xz_filters.py
	python3 tests/test_c_lzma_alone.py
	python3 tests/test_c_arc_lzma.py
	python3 tests/test_c_bzip2_dec.py
	python3 tests/test_c_deflate.py
	python3 tests/test_c_zstd_enc.py
	python3 tests/test_c_arc_pack_sel.py
	python3 tests/test_c_arc_edit.py
	python3 tests/test_arc_edit_ui.py
	python3 tests/test_c_arc_pack.py
	python3 tests/test_c_arc_zstd.py
	python3 tests/test_c_arc_xz.py
	python3 tests/test_c_arc_bzip2.py
	python3 tests/test_c_arc_index.py
	python3 tests/test_c_arc_tar.py
	python3 tests/test_c_arc_ar.py
	python3 tests/test_c_arc_cpio.py
	python3 tests/test_c_arc_rpm.py
	python3 tests/test_c_arc_oci.py
	python3 tests/test_c_arc_iso.py
	python3 tests/test_c_arc_7z.py
	python3 tests/test_c_arc_nest.py
	python3 tests/test_doc_links.py
	python3 tests/test_c_arc_zip.py
	python3 tests/test_c_arc_vfs.py
	python3 tests/test_c_arc_detect.py
	python3 tests/test_c_arc_unpack.py
	python3 tests/test_arc_unpack_ui.py
	python3 tests/test_arc_pack_ui.py
	python3 tests/test_arc_enter_ui.py
	python3 tests/test_arc_goto_exit_ui.py
	python3 tests/test_arc_view_temp.py
	python3 tests/test_c_arc_open_bg.py
	python3 tests/test_c_arc_preview.py
	python3 tests/test_c_arc_temp.py
	python3 tests/test_arc_open_ui.py
	python3 tests/test_arc_preview_ui.py
	python3 tests/test_c_config_arc.py
	python3 tests/test_c_string.py
	python3 tests/test_c_syscall.py
	python3 tests/test_c_fsmeta.py
	python3 tests/test_c_try.py
	python3 tests/test_c_memory.py
	python3 tests/test_c_memcheck.py
	python3 tests/test_c_core_files.py
	python3 tests/test_c_config_expand.py
	python3 tests/test_c_config.py
	python3 tests/test_c_tui_data.py
	python3 tests/test_c_input.py
	python3 tests/test_c_i18n.py
	python3 tests/test_c_i18n_table.py
	python3 tests/test_c_app_api.py
	python3 tests/test_c_harness_utils.py
	python3 tests/test_headless.py
	python3 tests/test_cli_arc.py
	python3 tests/test_cli_ssh.py
	python3 tests/test_run_tests.py
	python3 tests/test_c_screen.py
	python3 tests/test_c_img.py
	python3 tests/test_c_img_out.py
	python3 tests/test_c_fs_small.py
	python3 tests/test_c_dir_search.py
	python3 tests/test_c_dir_fuzzy.py
	python3 tests/test_c_du_tables.py
	python3 tests/test_c_du_walk.py
	python3 tests/test_c_du_populate.py
	python3 tests/test_c_trash.py
	python3 tests/test_undo_ui.py
	python3 tests/test_trash_marks_ui.py
	python3 tests/test_undo_rename_ui.py
	python3 tests/test_move_same_ui.py
	python3 tests/test_no_loss_ui.py
	python3 tests/test_small_fixes_ui.py
	python3 tests/test_edit_ui.py
	python3 tests/test_c_nav_state.py
	python3 tests/test_c_git_trust.py
	python3 tests/test_c_dir_watch.py
	python3 tests/test_c_fops_small.py
	python3 tests/test_c_fops_overwrite.py
	python3 tests/test_c_pkg_fetch.py
	python3 tests/test_c_dir_cache.py
	python3 tests/test_c_git_status.py
	python3 tests/test_c_preview.py
	python3 tests/test_c_img_core.py
	python3 tests/test_c_dir_sort.py
	python3 tests/test_c_dir_model_stat.py
	python3 tests/test_c_dir_model.py
	python3 tests/test_c_dir_model_filter.py
	python3 tests/test_c_dir_model_load.py
	python3 tests/test_c_file_ops.py
	python3 tests/test_c_file_ops_copy.py
	python3 tests/test_copy_metadata.py
	python3 tests/test_c_file_ops_delete.py
	python3 tests/test_c_seu_guard.py
	python3 tests/test_c_task.py
	python3 tests/test_c_task_control.py
	python3 tests/test_c_task_lane.py
	python3 tests/test_parallel_ui.py
	python3 tests/test_c_task_conflict.py
	python3 tests/test_c_pkg_verify.py
	python3 tests/test_c_pkg_registry.py
	python3 tests/test_c_pkg_regsync.py
	python3 tests/test_vfs_packages.py
	python3 tests/test_vfs_ui.py
	python3 tests/test_vfs_async.py
	python3 tests/test_sftp.py
	python3 tests/test_sftp_login.py
	python3 tests/test_sftp_write.py
	python3 tests/test_sftp_write_ui.py
	python3 tests/test_sftp_edit.py
	python3 tests/test_sftp_part.py
	python3 tests/test_vfs_write.py
	python3 tests/test_vfs_write_ui.py
	python3 tests/test_vfs_rclone.py
	python3 tests/test_root_job.py
	python3 tests/test_sync.py
	python3 tests/test_sync_ui.py
	python3 tests/test_c_sftp_proto.py
	python3 tests/test_oci_image.py
	python3 tests/test_start_faults.py
	python3 tests/test_copy_seu.py
	python3 tests/test_short_cancel.py
	python3 tests/test_crash_consistency.py
	python3 tests/test_oom.py
	python3 tests/test_state_crash.py
	python3 tests/test_delete_crash.py
	python3 tests/test_archive_crash.py
	python3 tests/test_c_pkg_archive.py
	python3 tests/test_c_pkg_unpack.py
	python3 tests/test_c_pkg_manager.py
	python3 tests/test_c_pkg_cli.py
	python3 tests/test_c_pkg_actions.py
	python3 tests/test_c_pkg_vfs.py
	python3 tests/test_c_pkg_vfs_pane.py
	python3 tests/test_c_pkg_popup.py
	python3 tests/test_c_status_bar.py
	python3 tests/test_c_ui_leaf1.py
	python3 tests/test_c_file_pane_layout.py
	python3 tests/test_c_syntax.py
	python3 tests/test_c_elf_inspect.py
	python3 tests/test_c_elf_sections.py
	python3 tests/test_c_dialogs_input_keys.py
	python3 tests/test_c_git_du_render.py
	python3 tests/test_c_img_overlay.py
	python3 tests/test_c_img_cells.py
	python3 tests/test_c_img_preview_api.py
	python3 tests/test_c_viewer_scrollbar.py
	python3 tests/test_c_viewer_zoom.py
	python3 tests/test_c_dialog_base.py
	python3 tests/test_c_dialog_input.py
	python3 tests/test_c_conflict_dialog.py
	python3 tests/test_c_attr_dialogs.py
	python3 tests/test_c_info_dialog.py
	python3 tests/test_c_view_as_dialog.py
	python3 tests/test_c_bookmark_dlg.py
	python3 tests/test_c_search_dialog.py
	python3 tests/test_c_fuzzy_dialog.py
	python3 tests/test_c_user_menu_dlg.py
	python3 tests/test_c_bulk_rename.py
	python3 tests/test_c_progress_dialog.py
	python3 tests/test_c_du_progress_dlg.py
	python3 tests/test_c_dialog_help.py
	python3 tests/test_c_pkg_dialog.py
	python3 tests/test_c_viewer_pixels.py
	python3 tests/test_c_viewer_image.py
	python3 tests/test_c_hex_edit.py
	python3 tests/test_c_viewer_dialog.py
	python3 tests/test_c_preview_mode.py
	python3 tests/test_c_preview_pane.py
	python3 tests/test_c_term_pane.py
	python3 tests/test_c_function_bar.py
	python3 tests/test_c_header_bar.py
	python3 tests/test_c_file_pane_tabs.py
	python3 tests/test_c_file_pane_keys.py
	python3 tests/test_c_file_pane_mouse.py
	python3 tests/test_c_popup_menu.py
	python3 tests/test_c_file_pane_render.py
	python3 tests/test_c_file_pane.py
	python3 tests/test_c_app_leaf1.py
	python3 tests/test_c_app_du_cmd.py
	python3 tests/test_c_app_task.py
	python3 tests/test_c_task_queue.py
	python3 tests/test_task_queue_ui.py
	python3 tests/test_keep_jobs_ui.py
	python3 tests/test_c_logout_kills.py
	python3 tests/test_copy_verify_ui.py
	python3 tests/test_c_ops_log.py
	python3 tests/test_ops_log_ui.py
	python3 tests/test_trash_worker_ui.py
	python3 tests/test_c_tz_local.py
	python3 tests/test_c_app_menu_open.py
	python3 tests/test_c_app_cmds.py
	python3 tests/test_c_app_attr.py
	python3 tests/test_c_app_ext.py
	python3 tests/test_c_app_close_dialog.py
	python3 tests/test_c_app_layout.py
	python3 tests/test_c_app_keys.py
	python3 tests/test_c_app_tabs.py
	python3 tests/test_c_app_pane_cmds.py
	python3 tests/test_c_app_events.py
	python3 tests/test_c_app_loop.py
	python3 tests/test_c_app.py
	python3 tests/test_c_main.py
	python3 tests/test_aarch64_full.py
	python3 tests/test_c_stack_align.py
	python3 tests/test_c_guards.py
	python3 tests/test_abi_layouts.py
	python3 tests/test_gen_abi.py
	python3 tests/test_c_ui_oop.py
	python3 tests/test_pty.py
	python3 tests/test_tmpdir_cleanup.py
	python3 tests/test_fs_reliability.py
	python3 tests/test_performance_dir.py
	python3 tests/test_bg_tasks.py
	python3 tests/test_c_drop_stack.py
	python3 tests/test_drop_stack_ui.py
	python3 tests/test_fastpath.py
	python3 tests/test_choosedir.py
	python3 tests/test_config_usermenu.py
	python3 tests/test_nav_tabs.py
	python3 tests/test_search_virtual.py
	python3 tests/test_search_ui.py
	python3 tests/test_tabs_places_ui.py
	python3 tests/test_list_changes_ui.py
	python3 tests/test_folder_places_ui.py
	python3 tests/test_pane_views_ui.py
	python3 tests/test_pane_upkeep_ui.py
	python3 tests/test_keys_ui.py
	python3 tests/test_mouse_setting_ui.py
	python3 tests/test_no_mouse_ui.py
	python3 tests/test_swap_ui.py
	python3 tests/test_width_ui.py
	python3 tests/test_quick_search_ui.py
	python3 tests/test_viewer_edit_ui.py
	python3 tests/test_trash_undo_attr.py
	python3 tests/test_fuzzy_palette.py
	python3 tests/test_img_preview.py
	python3 tests/test_image_formats.py
	python3 tests/test_image_quality.py
	python3 tests/test_security_reliability.py
	python3 tests/test_disk_usage.py
	python3 tests/test_du_progress.py
	python3 tests/test_du_sizes.py
	python3 tests/test_archive_vfs.py
	python3 tests/test_arc_readonly.py
	python3 tests/test_arc_fuzz.py
	python3 tests/test_git_status.py
	python3 tests/test_bulk_rename.py
	python3 tests/test_viewer_pro.py
	python3 tests/test_c_viewer_follow.py
	python3 tests/test_c_regex.py
	python3 tests/test_c_edit_text.py
	python3 tests/test_c_log_level.py
	python3 tests/test_viewer_filter_ui.py
	python3 tests/test_viewer_wrap_ui.py
	python3 tests/test_viewer_unpack_ui.py
	python3 tests/test_viewer_follow_ui.py
	python3 tests/test_c_text_diff.py
	python3 tests/test_diff_ui.py
	python3 tests/test_c_proc_locks.py
	python3 tests/test_locks_ui.py
	python3 tests/test_c_arc_crypt.py
	python3 tests/test_c_arc_7z_aes.py
	python3 tests/test_arc_password_ui.py
	python3 tests/test_diff_menu_clip.py
	python3 tests/test_term_pane.py
	python3 tests/test_term_panel_ui.py
	python3 tests/test_nav_viewer.py
	python3 tests/test_event_loop.py
	python3 tests/test_kbd_layout.py
	python3 tests/test_keymap.py
	python3 tests/test_packaging.py
	python3 tests/test_help_instruction.py
	python3 tests/test_lang_packs.py
	python3 tests/test_ui_visual.py
	python3 tests/test_pkg_manager.py
	python3 tests/test_pkg_extensions.py
	python3 tests/test_pkg_improvements.py
	python3 tests/test_reliability_audit.py
	python3 tests/test_fault_injection.py
	python3 tests/test_delete_ebusy.py
	python3 tests/test_move_seu.py
	python3 tests/test_smart_runner.py
	python3 tests/test_try_using_and_security.py
	python3 tests/test_security_fixes.py
	python3 tests/test_perf_and_arch_fixes.py
	python3 tests/test_critical_fixes.py
	python3 tests/test_medium_fixes.py
	python3 tests/test_audit_regressions_parsers.py
	python3 tests/test_audit_regressions_mem.py
	python3 tests/test_audit_regressions_io.py
	python3 tests/test_audit_regressions_sig.py
	python3 tests/test_crash_regressions.py
	python3 tests/test_archive_hardening.py
	python3 tests/test_cmd_expand_safety.py
	python3 tests/test_git_trust.py
	python3 tests/test_untrusted_names.py
	python3 tests/test_trash_spec.py
	python3 tests/test_copy_overwrite_atomic.py
	python3 tests/test_config_limits.py
	python3 tests/test_decoder_bounds.py
	python3 tests/test_elf_hardening.py
	python3 tests/test_isolate.py
	python3 tests/test_arc_isolate.py
	python3 tests/test_pane_scrollbar.py
	python3 tests/test_audit_live_regs.py

test-smart: $(TARGET)
	python3 tests/run_smart_tests.py

audit-all: $(TARGET) $(BUILD)/duop.sym
	python3 .agents/skills/duop-reliability-audit/scripts/audit_stack_abi.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_cfg_stack.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_syscall_clobber.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_abi_regs.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_oop_vtables.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_fd_eintr.py
	python3 .agents/skills/duop-reliability-audit/scripts/audit_elf_hardening.py $(TARGET)
	python3 .agents/skills/duop-reliability-audit/scripts/audit_live_regs.py $(BUILD)/duop.sym
	python3 .agents/skills/duop-docs-sync/scripts/gen_symbols_catalog.py --check
	gcc -O2 -Wall -Wextra tools/abi_verify.c -o $(BUILD)/abi_verify && $(BUILD)/abi_verify include/os/linux/x86_64/pal_target.inc

symbols:
	python3 .agents/skills/duop-docs-sync/scripts/gen_symbols_catalog.py

symbols-check:
	python3 .agents/skills/duop-docs-sync/scripts/gen_symbols_catalog.py --check

memcheck:
	$(MAKE) MEMCHECK=1
	python3 tests/test_memcheck.py

verify:
	./.agents/skills/duop-pty-verify/scripts/verify_build.sh

hooks:
	git config core.hooksPath .githooks
	chmod +x .githooks/* .agents/hooks/*.py .agents/skills/*/scripts/*

-include $(shell find $(BUILD) $(HB) $(ST) -name '*.d' 2>/dev/null)

clean:
	rm -rf $(BUILD) $(HB) $(TARGET) build_mc build_aarch64 build_aarch64_headless build_headless build_selftest duop_memcheck
