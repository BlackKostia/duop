# src/os/linux/x86_64/pal_uring.s - Linux x86-64 io_uring parallel statx PAL adapter
.intel_syntax noprefix

.include "pal.inc"

.equ URING_DEPTH, 256           # in-flight window (rolling: refilled as completions arrive)
.equ URING_BATCH_MIN, 16
.equ STATX_ARENA_SZ, (URING_DEPTH * KSTATX_SIZE)

.section .bss
.align 8
g_uring_sq_sz:      .space 8
g_uring_cq_sz:      .space 8
g_uring_sqes_sz:    .space 8
g_uring_sq_ptr:     .space 8
g_uring_cq_ptr:     .space 8
g_uring_sqes_ptr:   .space 8
g_uring_statx_buf:  .space 8
g_uring_sq_head:    .space 8
g_uring_sq_tail:    .space 8
g_uring_sq_array:   .space 8
g_uring_cq_head:    .space 8
g_uring_cq_tail:    .space 8
g_uring_cqes:       .space 8
g_uring_state:      .space 4    # 0 = uninitialized, 1 = active, -1 = unavailable
g_uring_fd:         .space 4
g_uring_owner_pid:  .space 4
g_uring_sq_mask:    .space 4
g_uring_cq_mask:    .space 4
g_uring_free:       .space URING_DEPTH   # stack of free statx arena slots

.section .text
.global os_batch_stat
.global os_uring_shutdown
.global os_uring_atfork_reset

.extern os_statat

# void copy_statx_to_filestat(FileStat *dst, const struct statx *src)
copy_statx_to_filestat:
    mov eax, [rsi + KSTATX_DEV_MAJOR]
    mov ecx, [rsi + KSTATX_DEV_MINOR]
    # gnu_dev_makedev(maj, min)
    mov r8d, eax; and r8d, 0xfff; shl r8, 8                         # (maj & 0xfff) << 8
    and eax, 0xfffff000; mov edx, eax; shl rdx, 32; or r8, rdx      # | (maj & ~0xfff) << 32
    mov r9d, ecx; and r9d, 0xff; or r8, r9                          # | (min & 0xff)
    and ecx, 0xffffff00; mov edx, ecx; shl rdx, 12; or r8, rdx      # | (min & ~0xff) << 12
    mov [rdi + FileStat.dev], r8

    mov rax, [rsi + KSTATX_INO]
    mov [rdi + FileStat.ino], rax
    mov rax, [rsi + KSTATX_ST_SIZE]
    mov [rdi + FileStat.size], rax
    mov rax, [rsi + KSTATX_MTIME]
    mov [rdi + FileStat.mtime], rax
    movzx eax, word ptr [rsi + KSTATX_MODE]
    mov [rdi + FileStat.mode], eax
    mov eax, [rsi + KSTATX_MTIME + 8]
    mov [rdi + FileStat.mtime_nsec], eax
    mov eax, [rsi + KSTATX_NLINK]
    mov [rdi + FileStat.nlink], rax
    mov eax, [rsi + KSTATX_UID]
    mov [rdi + FileStat.uid], eax
    mov eax, [rsi + KSTATX_GID]
    mov [rdi + FileStat.gid], eax
    ret

# void os_uring_shutdown(void)
os_uring_shutdown:
    lea rdi, [rip + g_uring_statx_buf]
    mov rsi, STATX_ARENA_SZ
    call uring_unmap
    lea rdi, [rip + g_uring_sqes_ptr]
    mov rsi, [rip + g_uring_sqes_sz]
    call uring_unmap
    lea rdi, [rip + g_uring_cq_ptr]
    mov rsi, [rip + g_uring_cq_sz]
    test rsi, rsi                     # 0: the CQ ring lives in the SQ mapping
    jz .Lous_sq
    call uring_unmap
.Lous_sq:
    lea rdi, [rip + g_uring_sq_ptr]
    mov rsi, [rip + g_uring_sq_sz]
    call uring_unmap
    mov qword ptr [rip + g_uring_cq_ptr], 0
    cmp dword ptr [rip + g_uring_state], 1
    jne .Lous_done
    mov edi, [rip + g_uring_fd]
    test edi, edi
    js .Lous_done
    mov eax, OS_SYS_close
    syscall
.Lous_done:
    mov dword ptr [rip + g_uring_fd], -1
    mov dword ptr [rip + g_uring_state], 0
    ret

# void os_uring_atfork_reset(void) - drop inherited ring mappings/fd in a forked child
os_uring_atfork_reset:
    jmp os_uring_shutdown

# Internal: munmap(*rdi, rsi) when *rdi is set, then *rdi = 0 (clobbers rax, rcx, rdx, rdi, r11)
uring_unmap:
    mov rdx, rdi
    mov rdi, [rdx]
    test rdi, rdi
    jz .Luu_done
    mov eax, OS_SYS_munmap
    syscall
    mov qword ptr [rdx], 0
.Luu_done:
    ret

# Internal: mmap(NULL, rsi, RW, MAP_SHARED|MAP_POPULATE, ring fd r12d, offset r9) -> rax; "jae" = failed
uring_map:
    xor edi, edi
    mov edx, PROT_READ | PROT_WRITE
    mov r10d, MAP_SHARED | MAP_POPULATE
    mov r8d, r12d
    mov eax, OS_SYS_mmap
    syscall
    cmp rax, -4096
    ret

# Internal: free-slot stack g_uring_free[0..URING_DEPTH) = identity (every arena slot is free)
uring_slots_init:
    xor ecx, ecx
    lea rdx, [rip + g_uring_free]
.Lusi_loop:
    mov [rdx + rcx], cl
    inc ecx
    cmp ecx, URING_DEPTH
    jb .Lusi_loop
    ret

# int os_uring_init(void) -> returns 0 on success, -1 on failure
# The io_uring_params live at [rsp] of its frame; its __steps run on that frame and see them at [rsp + 16].
os_uring_init:
    push rbx; push r12; push r13; push r14; sub rsp, 136
    xor eax, eax; mov ecx, 15; mov rdi, rsp; rep stosq   # setup flags stay 0: io_uring fds are always O_CLOEXEC
    mov edi, URING_DEPTH; mov rsi, rsp
    mov eax, OS_SYS_io_uring_setup; syscall
    test eax, eax; js .Loui_fail
    mov r12d, eax; mov [rip + g_uring_fd], eax
    mov edi, r12d; mov esi, F_SETFD; mov edx, FD_CLOEXEC; mov eax, OS_SYS_fcntl; syscall
    test eax, eax; js .Loui_fail_cleanup
    OS_GETPID
    mov [rip + g_uring_owner_pid], eax
    # sq_off.array == 0 means the ring has no SQ index array (IORING_SETUP_NO_SQARRAY): unusable here
    cmp dword ptr [rsp + KIOU_P_SQ_OFF + KIOU_SQO_ARRAY], 0
    je .Loui_fail_cleanup
    call os_uring_init__maps
    test eax, eax
    js .Loui_fail_cleanup
    call os_uring_init__ptrs
    mov dword ptr [rip + g_uring_state], 1
    xor eax, eax
    jmp .Loui_ret
.Loui_fail_cleanup:
    mov dword ptr [rip + g_uring_state], 1
    call os_uring_shutdown
.Loui_fail:
    mov dword ptr [rip + g_uring_state], -1
    mov eax, -1
.Loui_ret:
    add rsp, 136
    pop r14; pop r13; pop r12; pop rbx
    ret

# os_uring_init step: the SQ and CQ rings (one mapping with IORING_FEAT_SINGLE_MMAP), the SQE array and the scratch statx arena;
# eax = 0, or -1 when a mapping failed
os_uring_init__maps:
    lea rsp, [rsp - 8]
    mov r13d, [rsp + 16 + KIOU_P_SQ_OFF + KIOU_SQO_ARRAY]       # sring_sz = sq_off.array + sq_entries * 4
    mov ecx, [rsp + 16 + KIOU_P_SQ_ENT]
    shl rcx, 2
    add r13, rcx
    mov r14d, [rsp + 16 + KIOU_P_CQ_OFF + KIOU_CQO_CQES]        # cring_sz = cq_off.cqes + cq_entries * 16
    mov ecx, [rsp + 16 + KIOU_P_CQ_ENT]
    imul rcx, rcx, KCQE_SIZE
    add r14, rcx
    test dword ptr [rsp + 16 + KIOU_P_FEAT], IORING_FEAT_SINGLE_MMAP
    jz .Loir_sq
    cmp r14, r13
    cmova r13, r14
.Loir_sq:
    mov rsi, r13
    mov r9, IORING_OFF_SQ_RING
    call uring_map
    jae .Loir_fail
    mov [rip + g_uring_sq_ptr], rax
    mov [rip + g_uring_sq_sz], r13
    mov [rip + g_uring_cq_ptr], rax         # the CQ ring in the same mapping until it gets its own (size 0: not unmapped by itself)
    mov qword ptr [rip + g_uring_cq_sz], 0
    test dword ptr [rsp + 16 + KIOU_P_FEAT], IORING_FEAT_SINGLE_MMAP
    jnz .Loir_sqes
    mov rsi, r14
    mov r9, IORING_OFF_CQ_RING
    call uring_map
    jae .Loir_fail
    mov [rip + g_uring_cq_ptr], rax
    mov [rip + g_uring_cq_sz], r14
.Loir_sqes:
    mov esi, [rsp + 16 + KIOU_P_SQ_ENT]
    imul rsi, rsi, KSQE_SIZE
    mov [rip + g_uring_sqes_sz], rsi
    mov r9, IORING_OFF_SQES
    call uring_map
    jae .Loir_fail
    mov [rip + g_uring_sqes_ptr], rax
    xor edi, edi
    mov rsi, STATX_ARENA_SZ
    mov edx, PROT_READ | PROT_WRITE
    mov r10d, MAP_PRIVATE_ANON
    mov r8d, -1
    xor r9d, r9d
    mov eax, OS_SYS_mmap
    syscall
    cmp rax, -4096
    jae .Loir_fail
    mov [rip + g_uring_statx_buf], rax
    xor eax, eax
    jmp .Loir_ret
.Loir_fail:
    mov eax, -1
.Loir_ret:
    lea rsp, [rsp + 8]
    ret

# os_uring_init step: the head / tail / mask / array / CQE pointers from the ring offsets in the params
os_uring_init__ptrs:
    lea rsp, [rsp - 8]
    mov rbx, [rip + g_uring_sq_ptr]
    mov rcx, [rip + g_uring_cq_ptr]
    mov eax, [rsp + 16 + KIOU_P_SQ_OFF + KIOU_SQO_HEAD]
    add rax, rbx
    mov [rip + g_uring_sq_head], rax
    mov eax, [rsp + 16 + KIOU_P_SQ_OFF + KIOU_SQO_TAIL]
    add rax, rbx
    mov [rip + g_uring_sq_tail], rax
    mov eax, [rsp + 16 + KIOU_P_SQ_OFF + KIOU_SQO_MASK]
    mov eax, [rbx + rax]
    mov [rip + g_uring_sq_mask], eax
    mov eax, [rsp + 16 + KIOU_P_SQ_OFF + KIOU_SQO_ARRAY]
    add rax, rbx
    mov [rip + g_uring_sq_array], rax
    mov eax, [rsp + 16 + KIOU_P_CQ_OFF + KIOU_CQO_HEAD]
    add rax, rcx
    mov [rip + g_uring_cq_head], rax
    mov eax, [rsp + 16 + KIOU_P_CQ_OFF + KIOU_CQO_TAIL]
    add rax, rcx
    mov [rip + g_uring_cq_tail], rax
    mov eax, [rsp + 16 + KIOU_P_CQ_OFF + KIOU_CQO_MASK]
    mov eax, [rcx + rax]
    mov [rip + g_uring_cq_mask], eax
    mov eax, [rsp + 16 + KIOU_P_CQ_OFF + KIOU_CQO_CQES]
    add rax, rcx
    mov [rip + g_uring_cqes], rax
    lea rsp, [rsp + 8]
    ret

# int os_batch_stat(int dirfd, const char * const *names, FileStat *out_stats,
#                   int32_t *out_errs, size_t count, int follow_symlinks)
# Populates out_stats[0..count-1] and optional out_errs[0..count-1] (0 or -errno).
# io_uring path keeps up to URING_DEPTH statx requests in flight as a rolling window: every
# io_uring_enter submits the newly prepared SQEs and returns as soon as >= 1 completes; each
# reaped CQE frees its arena slot, which is immediately reused (no drain barrier per batch).
# Frame: [rsp+0]=count [8]=next [16]=out_stats [24]=out_errs [32]=follow(d) [36]=statx_flags(d)
#        [40]=done [48]=dirfd(d) [52]=in_flight(d) [56]=unsubmitted [64]=free_top(d); the __steps see it 16 bytes higher; r12 = names.
# Returns 0 when the batch finishes.
os_batch_stat:
    test r8, r8
    jz .Lobs_ret_zero
    push rbx; push rbp; push r12; push r13; push r14; push r15; sub rsp, 72
    mov [rsp + 0], r8
    mov [rsp + 16], rdx
    mov [rsp + 24], rcx
    mov [rsp + 32], r9d
    mov [rsp + 48], edi
    xor eax, eax
    mov [rsp + 8], rax
    mov [rsp + 40], rax
    mov [rsp + 52], eax
    mov [rsp + 56], rax
    test r9d, r9d
    jnz .Lobs_flags_ok
    mov eax, AT_SYMLINK_NOFOLLOW
.Lobs_flags_ok:
    mov [rsp + 36], eax
    mov r12, rsi                      # names**
    cmp r8, URING_BATCH_MIN
    jb .Lobs_fallback
    mov eax, [rip + g_uring_state]          # the ring of this process, set up on first use (a forked child drops the parent's)
    cmp eax, -1
    je .Lobs_fallback
    test eax, eax
    jz .Lobs_try_init
    OS_GETPID
    cmp eax, [rip + g_uring_owner_pid]
    je .Lobs_init_free
    call os_uring_shutdown
.Lobs_try_init:
    call os_uring_init
    test eax, eax
    js .Lobs_fallback
.Lobs_init_free:
    call uring_slots_init
    mov dword ptr [rsp + 64], URING_DEPTH
.Lobs_roll:
    mov rax, [rsp + 40]
    cmp rax, [rsp + 0]
    jae .Lobs_done_ok
    call os_batch_stat__submit
    test rax, rax
    js .Lobs_uring_err
    call os_batch_stat__reap
    test eax, eax
    jns .Lobs_roll
.Lobs_uring_err:
    # Disable the ring and redo the whole batch synchronously (always correct)
    call os_uring_shutdown
    mov dword ptr [rip + g_uring_state], -1
    mov qword ptr [rsp + 8], 0
.Lobs_fallback:
    call os_batch_stat__sync
.Lobs_done_ok:
    add rsp, 72
    pop r15; pop r14; pop r13; pop r12; pop rbp; pop rbx
.Lobs_ret_zero:
    xor eax, eax
    ret

# os_batch_stat step: a STATX SQE in every free window slot while items remain, the new SQ tail published, the pending SQEs submitted with
# a wait for >= 1 completion while any is in flight; rax < 0 when the ring failed (-EINTR counts as 0)
os_batch_stat__submit:
    lea rsp, [rsp - 8]
    mov rax, [rip + g_uring_sq_tail]
    mov r14d, [rax]                   # local sq tail
    xor ebp, ebp                      # prepared this round
.Lobsf_loop:
    mov rax, [rsp + 24]               # next
    cmp rax, [rsp + 16]               # count
    jae .Lobsf_publish
    cmp dword ptr [rsp + 68], URING_DEPTH
    jae .Lobsf_publish
    dec dword ptr [rsp + 80]
    mov ecx, [rsp + 80]
    lea rdx, [rip + g_uring_free]
    movzx r13d, byte ptr [rdx + rcx]  # arena slot
    mov edx, r14d
    add edx, ebp
    and edx, [rip + g_uring_sq_mask]        # sqe index
    mov eax, edx
    shl rax, 6
    mov rdi, [rip + g_uring_sqes_ptr]
    add rdi, rax
    xor eax, eax; mov ecx, 8; rep stosq; sub rdi, KSQE_SIZE
    mov byte ptr [rdi + KSQE_OP], IORING_OP_STATX
    mov eax, [rsp + 64]               # dirfd
    mov [rdi + KSQE_FD], eax
    mov rax, r13
    shl rax, 8                        # slot * KSTATX_SIZE
    add rax, [rip + g_uring_statx_buf]
    mov [rdi + KSQE_OFF], rax
    mov rax, [rsp + 24]
    mov rcx, [r12 + rax * 8]
    mov [rdi + KSQE_ADDR], rcx
    mov dword ptr [rdi + KSQE_LEN], STATX_BASIC_STATS
    mov ecx, [rsp + 52]; or ecx, 0x4000 # statx flags | AT_STATX_DONT_SYNC
    mov [rdi + KSQE_STATX_FLAGS], ecx
    shl rax, 8
    or rax, r13                       # udata = item << 8 | slot
    mov [rdi + KSQE_UDATA], rax
    mov rax, [rip + g_uring_sq_array]
    mov [rax + rdx * 4], edx
    inc qword ptr [rsp + 24]
    inc dword ptr [rsp + 68]
    inc ebp
    jmp .Lobsf_loop
.Lobsf_publish:
    sfence
    add r14d, ebp
    mov rax, [rip + g_uring_sq_tail]
    mov [rax], r14d
    add [rsp + 72], rbp               # unsubmitted
    mov edi, [rip + g_uring_fd]
    mov esi, [rsp + 72]               # to_submit
    xor edx, edx
    cmp dword ptr [rsp + 68], 0
    je .Lobse_go
    mov edx, 1                        # min_complete
.Lobse_go:
    mov r10d, IORING_ENTER_GETEVENTS
    xor r8d, r8d
    xor r9d, r9d
    mov eax, OS_SYS_io_uring_enter
    syscall
    cmp rax, -EINTR
    je .Lobse_intr
    test rax, rax
    js .Lobse_done
    sub [rsp + 72], rax
    jmp .Lobse_done
.Lobse_intr:
    xor eax, eax
.Lobse_done:
    lea rsp, [rsp + 8]
    ret

# os_batch_stat step: reap every available completion into out_stats / out_errs and recycle its arena slot; eax < 0 for a CQE outside the batch
os_batch_stat__reap:
    lea rsp, [rsp - 8]
    mov rax, [rip + g_uring_cq_head]
    mov r13d, [rax]                   # head
    mov rax, [rip + g_uring_cq_tail]
    mov r15d, [rax]                   # tail
    lfence
.Lobsp_loop:
    cmp r13d, r15d
    je .Lobsp_done
    mov eax, r13d
    and eax, [rip + g_uring_cq_mask]
    shl rax, 4
    add rax, [rip + g_uring_cqes]
    mov rbx, [rax + KCQE_UDATA]
    movsxd rbp, dword ptr [rax + KCQE_RES]
    mov r14, rbx
    shr r14, 8                        # item index
    and ebx, 0xFF                     # slot
    cmp r14, [rsp + 16]               # foreign/corrupted CQE must never index outside the batch
    jae .Lobsp_bad
    mov rax, [rsp + 40]               # out_errs
    test rax, rax
    jz .Lobsp_no_err
    mov [rax + r14 * 4], ebp
.Lobsp_no_err:
    test ebp, ebp
    jnz .Lobsp_slot_free
    imul rdi, r14, FileStat._size
    add rdi, [rsp + 32]               # out_stats
    mov rsi, rbx
    shl rsi, 8
    add rsi, [rip + g_uring_statx_buf]
    call copy_statx_to_filestat
.Lobsp_slot_free:
    mov ecx, [rsp + 80]
    lea rdx, [rip + g_uring_free]
    mov [rdx + rcx], bl
    inc dword ptr [rsp + 80]
    dec dword ptr [rsp + 68]
    inc qword ptr [rsp + 56]          # done
    inc r13d
    jmp .Lobsp_loop
.Lobsp_done:
    sfence
    mov rax, [rip + g_uring_cq_head]
    mov [rax], r13d
    xor eax, eax
    lea rsp, [rsp + 8]
    ret
.Lobsp_bad:
    mov eax, -1
    lea rsp, [rsp + 8]
    ret

# os_batch_stat step: os_statat for every item from `next` on (no ring, a small batch, or a ring that failed)
os_batch_stat__sync:
    lea rsp, [rsp - 8]
    mov rbx, [rsp + 24]               # next
    mov r13, [rsp + 16]               # count
    cmp rbx, r13
    jae .Lobsy_done
    imul r14, rbx, FileStat._size
    add r14, [rsp + 32]
    mov r15, [rsp + 40]
.Lobsy_loop:
    mov edi, [rsp + 64]
    mov rsi, [r12 + rbx * 8]
    mov rdx, r14
    mov ecx, [rsp + 48]               # follow
    call os_statat
    test r15, r15
    jz .Lobsy_next
    mov [r15 + rbx * 4], eax
.Lobsy_next:
    add r14, FileStat._size
    inc rbx
    cmp rbx, r13
    jb .Lobsy_loop
.Lobsy_done:
    lea rsp, [rsp + 8]
    ret
