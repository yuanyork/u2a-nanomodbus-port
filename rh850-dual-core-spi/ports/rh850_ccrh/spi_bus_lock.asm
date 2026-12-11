; CC-RH, RH850 G4MH. Link SPI_LOCK.bss in shared CRAM.
        .section "SPI_LOCK.bss", bss
        .align  4
spi_lock_word:
        .ds     4

        .section ".text", text
        .align  2
        .public _SpiBusLock_TryAcquire
        .public _SpiBusLock_Release

_SpiBusLock_TryAcquire:
        mov     #spi_lock_word, r6
        ldl.w   [r6], r10
        cmp     0, r10
        bnz     .busy
        mov     1, r10
        stc.w   r10, [r6]
        cmp     0, r10
        bz      .done
        syncm
.done:
        jmp     [lp]
.busy:
        cll
        mov     0, r10
        jmp     [lp]

_SpiBusLock_Release:
        mov     #spi_lock_word, r6
        syncm
        st.w    r0, 0[r6]
        syncm
        jmp     [lp]
