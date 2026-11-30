; ftp.inc - remote sides for Folder Compare: plain FTP (VF-02) through WinInet here, FTPS / SFTP through remote.c;
;           included by folder.asm

%define FT_USER  96              ; wchar[260]
%define FT_PASS  616             ; wchar[260]
%define FT_HOST  1136            ; wchar[260]
%define FT_PATH  1656            ; wchar[520]
%define FT_PORT  2700

; ftp_is_url(path) -> eax 1 if it starts with ftp:// (case-insensitive)
ftp_is_url:
    PROLOG 64
    mov rsi, rcx
    invoke _wcsnicmp, rsi, &s_ftp_scheme, 6
    test eax, eax
    setz al
    movzx eax, al
    EPILOG 64

; ftp_open(fold, side, url) -> eax 1 ok  (ftp://[user[:pass]@]host[:port]/path)
ftp_open:
    PROLOG 2800
    test qword [g_policy], 4
    jz .polok
    xor eax, eax
    EPILOG 2800
.polok:
    mov rbx, rcx
    mov r12d, edx
    lea rsi, [r8+12]                 ; after "ftp://"
    lea r13, [rsp+FT_USER]
    lea r14, [rsp+FT_PASS]
    lea r15, [rsp+FT_HOST]
    mov word [r13], 0
    mov word [r14], 0
    mov word [r15], 0
    ; end of the authority (first '/')
    mov rdi, rsi
.au:
    movzx eax, word [rdi]
    test eax, eax
    jz .aud
    cmp eax, '/'
    je .aud
    add rdi, 2
    jmp .au
.aud:
    ; last '@' inside the authority
    xor ebp, ebp
    mov rcx, rsi
.at:
    cmp rcx, rdi
    jae .atd
    cmp word [rcx], '@'
    jne .atn
    mov rbp, rcx
.atn:
    add rcx, 2
    jmp .at
.atd:
    test rbp, rbp
    jz .nocred
    ; user[:pass] = [rsi, rbp)
    mov rdx, r13
    mov rcx, rsi
.us:
    cmp rcx, rbp
    jae .usd
    cmp word [rcx], ':'
    je .pw
    lea rax, [r13+518]
    cmp rdx, rax
    jae .fail
    movzx eax, word [rcx]
    mov [rdx], ax
    add rdx, 2
    add rcx, 2
    jmp .us
.pw:
    mov word [rdx], 0
    add rcx, 2
    mov rdx, r14
.pwl:
    cmp rcx, rbp
    jae .usd
    lea rax, [r14+518]
    cmp rdx, rax
    jae .fail
    movzx eax, word [rcx]
    mov [rdx], ax
    add rdx, 2
    add rcx, 2
    jmp .pwl
.usd:
    mov word [rdx], 0
    lea rsi, [rbp+2]                 ; host starts after '@'
    jmp .host
.nocred:
    invoke wcscpy, r13, &s_anon
    invoke wcscpy, r14, &s_anonpw
.host:
    cmp word [r13], 0
    jne .hh
    invoke wcscpy, r13, &s_anon
.hh:
    mov dword [rsp+FT_PORT], 21    ; port
    mov rdx, r15
    mov rcx, rsi
.hl:
    cmp rcx, rdi
    jae .hld
    cmp word [rcx], ':'
    je .port
    lea rax, [r15+518]
    cmp rdx, rax
    jae .fail
    movzx eax, word [rcx]
    mov [rdx], ax
    add rdx, 2
    add rcx, 2
    jmp .hl
.port:
    mov word [rdx], 0
    add rcx, 2
    cmp rcx, rdi
    jae .fail
    xor eax, eax
.pl:
    cmp rcx, rdi
    jae .pld
    movzx edx, word [rcx]
    sub edx, '0'
    cmp edx, 9
    ja .fail
    imul eax, eax, 10
    add eax, edx
    cmp eax, 65535
    ja .fail
    add rcx, 2
    jmp .pl
.pld:
    test eax, eax
    jz .fail
    mov [rsp+FT_PORT], eax
    jmp .path
.hld:
    mov word [rdx], 0
.path:
    cmp word [r15], 0
    je .fail
    ; remote path (default "/"), without a trailing slash
    lea r13, [rsp+FT_PATH]
    mov word [r13], 0
    cmp word [rdi], 0
    je .pathd
    invoke wcslen, rdi
    cmp rax, 519
    ja .fail
    invoke wcscpy, r13, rdi
.pathd:
    invoke wcslen, r13
    test rax, rax
    jz .conn
    cmp word [r13+rax*2-2], '/'
    jne .conn
    mov word [r13+rax*2-2], 0
.conn:
    cmp qword [rbx+F_INET], 0
    jne .have
    invoke InternetOpenW, &s_agent, 0, 0, 0, 0
    mov [rbx+F_INET], rax
    test rax, rax
    jz .fail
.have:
    mov r14d, [rsp+FT_PORT]
    invoke InternetConnectW, [rbx+F_INET], r15, r14, &rsp+FT_USER, &rsp+FT_PASS, 1, 0x08000000, 0
    test rax, rax
    jz .fail
    mov [rbx+F_FTPC+r12*8], rax
    mov qword [rbx+F_KIND+r12*8], 2
    ; keep the remote base path
    lea rcx, [rbx+F_FTPP]
    test r12d, r12d
    jz .sp
    lea rcx, [rbx+F_FTPP+1040]
.sp:
    invoke wcscpy, rcx, &rsp+FT_PATH
    mov eax, 1
    EPILOG 2800
.fail:
    xor eax, eax
    EPILOG 2800

; ftp_remote(fold, side, rel, out) : out = base + "/" + rel with forward slashes
ftp_remote:
    PROLOG 64
    mov rbx, rcx
    mov rsi, r8
    mov rdi, r9
    lea rbp, [rbx+F_FTPP]
    test edx, edx
    jz .b
    lea rbp, [rbx+F_FTPP+1040]
.b:
    cmp word [rsi], 0
    jne .rel
    invoke _snwprintf, rdi, 1099, &f_ftp_root, rbp
    jmp .conv
.rel:
    invoke _snwprintf, rdi, 1099, &f_ftp_rel, rbp, rsi
.conv:
    xor ecx, ecx
.l:
    movzx eax, word [rdi+rcx*2]
    test eax, eax
    jz .d
    cmp eax, 0x5C
    jne .n
    mov word [rdi+rcx*2], '/'
.n:
    inc rcx
    jmp .l
.d:
    EPILOG 64

; ftp_enum(fold, side, rel, vec): children of a remote directory as TE entries
%define FE_PAT 96
%define FE_FD  2304
ftp_enum:
    PROLOG 2896
    mov r12, rcx
    mov r13d, edx
    mov r14, r8
    mov r15, r9
    invoke ftp_remote, r12, r13, r14, &rsp+FE_PAT
    bt qword [r12+F_RMF], r13
    jc .rm
    invoke wcslen, &rsp+FE_PAT
    cmp rax, 1000
    ja .d
    mov word [rsp+FE_PAT+rax*2], '/'
    mov word [rsp+FE_PAT+rax*2+2], '*'
    mov word [rsp+FE_PAT+rax*2+4], 0
    invoke FtpFindFirstFileW, [r12+F_FTPC+r13*8], &rsp+FE_PAT, &rsp+FE_FD, 0x80000000, 0
    test rax, rax
    jz .d
    mov rbx, rax
.loop:
    lea rsi, [rsp+FE_FD+FD_NAME]
    cmp word [rsi], '.'
    jne .nd
    cmp word [rsi+2], 0
    je .next
    cmp word [rsi+2], '.'
    jne .nd
    cmp word [rsi+4], 0
    je .next
.nd:
    invoke fold_excluded, r12, r14, rsi
    test eax, eax
    jnz .next
    invoke vec_push, r15, 32
    mov rdi, rax
    invoke str_dup, rsi
    mov [rdi], rax
    mov eax, [rsp+FE_FD+FD_ATTR]
    mov [rdi+8], eax
    mov dword [rdi+12], 0
    mov edx, [rsp+FE_FD+FD_SZHI]
    shl rdx, 32
    mov eax, [rsp+FE_FD+FD_SZLO]
    or rdx, rax
    mov [rdi+16], rdx
    mov rax, [rsp+FE_FD+FD_MTIME]
    mov [rdi+24], rax
.next:
    invoke InternetFindNextFileW, rbx, &rsp+FE_FD
    test eax, eax
    jnz .loop
    invoke InternetCloseHandle, rbx
    mov rax, [r15+8]
    cmp rax, 1
    jbe .d
    invoke qsort, [r15], rax, 32, &cmp_te
.d:
    EPILOG 2896
.rm:                                 ; FTPS / SFTP: the listing comes as an array of TE-shaped records
    invoke rm_list, [r12+F_FTPC+r13*8], &rsp+FE_PAT, &rsp+FE_FD
    test rax, rax
    jnz .rmgot
    cmp qword [rsp+FE_FD], 0
    je .d                            ; an empty directory
    mov dword [r12+F_SCANERR], 1     ; a directory that cannot be listed is an incomplete scan
    jmp .d
.rmgot:
    mov rbx, rax
    xor ebp, ebp
.rml:
    cmp rbp, [rsp+FE_FD]
    jae .rmd
    mov rax, rbp
    shl rax, 5
    lea rsi, [rbx+rax]
    invoke fold_excluded, r12, r14, [rsi]
    test eax, eax
    jnz .rmn
    invoke vec_push, r15, 32
    mov rdi, rax
    invoke str_dup, [rsi]
    mov [rdi], rax
    mov rax, [rsi+8]
    mov [rdi+8], rax
    mov rax, [rsi+16]
    mov [rdi+16], rax
    mov rax, [rsi+24]
    mov [rdi+24], rax
.rmn:
    inc rbp
    jmp .rml
.rmd:
    invoke rm_list_free, rbx, [rsp+FE_FD]
    mov rax, [r15+8]
    cmp rax, 1
    jbe .d
    invoke qsort, [r15], rax, 32, &cmp_te
    EPILOG 2896

; ftp_want(fold, rel, VA, VB): the files of this directory are about to be compared by content; an FTPS / SFTP
; side starts fetching the ones that will be downloaded (same name and size on the other side) ahead of the scan
ftp_want:
    PROLOG 2320
    mov r12, rcx
    mov r13, rdx
    mov r14, r8
    mov r15, r9
    test qword [r12+F_RMF], 1
    jz .b
    invoke ftp_remote, r12, 0, r13, &rsp+96
    invoke rm_want, [r12+F_FTPC], &rsp+96, [r14], [r14+8], [r15], [r15+8]
.b:
    test qword [r12+F_RMF], 2
    jz .d
    invoke ftp_remote, r12, 1, r13, &rsp+96
    invoke rm_want, [r12+F_FTPC+8], &rsp+96, [r15], [r15+8], [r14], [r14+8]
.d:
    EPILOG 2320

; mt_tol(fold) -> rax: how far two modification times may be apart and still count as equal
mt_tol:
    PROLOG 64
    mov rbx, rcx
    xor esi, esi
.s:
    cmp qword [rbx+F_KIND+rsi*8], 2
    jne .n
    bt qword [rbx+F_RMF], rsi
    jnc .coarse
    invoke rm_precise, [rbx+F_FTPC+rsi*8]
    test eax, eax
    jz .coarse
.n:
    inc esi
    cmp esi, 2
    jb .s
    mov rax, MTIME_TOL
    EPILOG 64
.coarse:
    mov rax, 900000000               ; FTP listings only have minute resolution: 90 s
    EPILOG 64

; ftp_download(fold, side, rel, local path) -> eax 1 ok
ftp_download:
    PROLOG 2400
    mov rbx, rcx
    mov r12d, edx
    mov r13, r9
    invoke ftp_remote, rbx, r12, r8, &rsp+96
    bt qword [rbx+F_RMF], r12
    jc .rm
    invoke FtpGetFileW, [rbx+F_FTPC+r12*8], &rsp+96, r13, 0, FILE_ATTRIBUTE_NORMAL, 2, 0
    EPILOG 2400
.rm:
    invoke rm_get, [rbx+F_FTPC+r12*8], &rsp+96, r13
    EPILOG 2400

; ftp_close(fold): connections and the session handle
ftp_close:
    PROLOG 64
    mov rbx, rcx
    mov rcx, [rbx+F_FTPC]
    test rcx, rcx
    jz .b
    test qword [rbx+F_RMF], 1
    jz .wa
    call rm_close
    jmp .ca
.wa:
    call InternetCloseHandle
.ca:
    mov qword [rbx+F_FTPC], 0
.b:
    mov rcx, [rbx+F_FTPC+8]
    test rcx, rcx
    jz .i
    test qword [rbx+F_RMF], 2
    jz .wb
    call rm_close
    jmp .cb
.wb:
    call InternetCloseHandle
.cb:
    mov qword [rbx+F_FTPC+8], 0
.i:
    mov qword [rbx+F_RMF], 0
    mov rcx, [rbx+F_INET]
    test rcx, rcx
    jz .d
    call InternetCloseHandle
    mov qword [rbx+F_INET], 0
.d:
    EPILOG 64
