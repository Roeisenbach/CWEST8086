// Assembler directives: TIMES, DD / DQ, RESB, ALIGN, ORG, strings, local labels
// and the NASM preprocessor. The expected bytes are NASM's own output for the
// same source (nasm -f bin); the second list has to fail with that message.
#include "asm.h"
#include <cstdio>
#include <string>
using namespace cw;

int main() {
    struct Same { const char* name; const char* src; const char* hex; };
    static const Same same[] = {
        { "times_db", "times 5 db 0xAA\nnop",
          "AAAAAAAAAA90" },
        { "times_insn", "times 3 nop\ntimes 2 mov ax, 5",
          "909090B80500B80500" },
        { "times_pad", "start: nop\nnop\ntimes 20-($-$$) db 0CCh\nend1: dw end1",
          "9090CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC1400" },
        { "times_expr", "N equ 3\ntimes N*2 db 1, 2",
          "010201020102010201020102" },
        { "times_dollar", "nop\ntimes 4 dw $\ntimes 3 jmp $",
          "900100010001000100EBFEEBFCEBFA" },
        { "db_string", "db 'Hello', 0\ndb \"a;b\", 13, 10",
          "48656C6C6F00613B620D0A" },
        { "dw_string", "dw 'abc'\ndw 'ab', 'a'\ndd 'abcde'",
          "61626300616261006162636465000000" },
        { "dd_dq", "dd 12345678h, -1\ndq 1",
          "78563412FFFFFFFF0100000000000000" },
        { "resb", "nop\nresb 3\nresw 2\nresd 1\nnop",
          "90000000000000000000000090" },
        { "align", "nop\nalign 8\nnop\nalign 16, db 0\nnop",
          "9090909090909090900000000000000090" },
        { "org", "org 100h\nstart: mov ax, start\nmov bx, msg\njmp start\nmsg: db 1\ndw $, $$",
          "B80001BB0801EBF80109010001" },
        { "bits", "bits 16\nsection .text\nglobal start\ncpu 8086\nstart: nop",
          "90" },
        { "brk_dir", "[bits 16]\n[org 0x10]\na: dw a",
          "1000" },
        { "label_nocolon", "buf db 1,2,3\nw1 dw buf\nr1 resb 2\nmov ax, r1\nt1 times 2 db 9\nmov cx, t1",
          "01020300000000B805000909B90A00" },
        { "locals", "one: nop\n.x: dec ax\njnz .x\ntwo: nop\n.x: dec bx\njnz .x\njmp one.x",
          "904875FD904B75FDEBF7" },
        { "char", "mov al, 'A'\nmov ax, 'AB'\ncmp al, 'z'-1\nadd al, 'a'-'A'",
          "B041B841423C790420" },
        { "ops", "mov ax, 1<<4 | 3\nmov bx, ~0 & 0F0h\nmov cx, (3+4)*2-1\nmov dx, 5*2+1\nmov si, 100h >> 2\nmov di, 5 ^ 1\nmov bp, 17 % 5",
          "B81300BBF000B90D00BA0B00BE4000BF0400BD0200" },
        { "mem", "S equ 4\nmov ax, [bx+S*2]\nmov ax, [bx-10-4]\nmov ax, [bp+si+(3+4)*2]\nmov cx, [S*100h]\nmov ax,[di-(2+3)]",
          "8B47088B47F28B420E8B0E00048B45FB" },
        { "nums", "mov ax, 0b1010\nmov bx, 17o\nmov cx, 17q\nmov dx, 0x1_0\nmov si, 1010_0101b\nmov di, 10d\nmov bp, $0ff\nmov al, 0h12",
          "B80A00BB0F00B90F00BA1000BEA500BF0A00BDFF00B012" },
        { "if", "%define A 1\n%if A = 1\nmov ax, 1\n%elif A = 2\nmov ax, 2\n%else\nmov ax, 3\n%endif\n%if A > 3 || (A == 1 && A != 2)\nnop\n%endif",
          "B8010090" },
        { "ifdef", "%define X\n%ifdef X\nnop\n%else\nhlt\n%endif\n%ifndef Y\ncli\n%ifdef X\nstd\n%endif\n%endif\n%undef X\n%ifdef X\nhlt\n%endif",
          "90FAFD" },
        { "nested_off", "%if 0\n%if 1\nhlt\n%else\nhlt\n%endif\nfoo bar\n%else\nnop\n%endif",
          "90" },
        { "assign_rep", "%assign i 0\n%rep 4\ndb i*2\n%assign i i+1\n%endrep",
          "00020406" },
        { "exitrep", "%assign i 0\n%rep 100\n%if i = 3\n%exitrep\n%endif\ndb i\n%assign i i+1\n%endrep\nnop",
          "00010290" },
        { "macro", "%macro bomb 2\npush ax\nmov %1, %2\npop ax\n%endmacro\nbomb bx, 5\nl: bomb cx, l",
          "50BB05005850B9050058" },
        { "macro_local", "%macro wait_n 1\nmov cx, %1\n%%again: loop %%again\n%endmacro\nwait_n 3\nwait_n 4",
          "B90300E2FEB90400E2FE" },
        { "macro_def", "%macro m 1-2 7\ndb %1, %2, %0\n%endmacro\nm 1\nm 1, 2",
          "010702010202" },
        { "macro_greedy", "%macro s 1+\ndb %1\n%endmacro\ns 'ab', 1, 2",
          "61620102" },
        { "macro_over", "%macro p 1\npush %1\n%endmacro\n%macro p 2\npush %1\npush %2\n%endmacro\np ax\np bx, cx",
          "505351" },
        { "macro_rep", "%macro nops 1\n%rep %1\nnop\n%endrep\n%endmacro\nnops 3\nnops 2",
          "9090909090" },
        { "fn_define", "%define at(o) [bx+o]\n%define twice(x) ((x)*2)\nmov ax, at(4)\nmov cx, twice(3+1)",
          "8B4704B90800" },
        { "xdefine", "%define a 1\n%xdefine b a\n%define a 2\ndb b, a",
          "0102" },
        { "idn", "%macro z 1\n%ifidni %1, ax\ndb 1\n%else\ndb 2\n%endif\n%endmacro\nz AX\nz bx",
          "0102" },
        { "jcc", "start: nop\njz start+1\njmp short $+4\nnop\nnop\nloop start",
          "9074FEEB029090E2F7" },
        { "equ_dollar", "msg: db 1,2,3\nlen equ $-msg\nmov cx, len",
          "010203B90300" },
        { "times_string", "times 2 db 'ab', 0",
          "616200616200" },
        { "comma_str", "db 'a,b', ','",
          "612C622C" },
        { "backq", "db `a\\n\\x41\\0`",
          "610A4100" },
        { "align_label", "nop\nalign 4\nx: dw x",
          "909090900400" },
        { "neg_db", "db -1, 255, -128\ndw -2",
          "FFFF80FEFF" },
    };
    struct Bad { const char* name; const char* src; const char* want; };
    static const Bad bad[] = {
        { "no endif", "%if 1\nnop", "%if without its %endif" },
        { "stray else", "%else", "without a %if above it" },
        { "no endmacro", "%macro a 1\nnop", "%macro without its %endmacro" },
        { "macro count", "%macro a 1\nnop\n%endmacro\na 1, 2", "doesn't take 2" },
        { "macro forever", "%macro a 0\na\n%endmacro\na", "keeps calling itself" },
        { "times past", "times 3 nop\ntimes 2-($-$$) db 0", "the count came to -1" },
        { "times alone", "times 3", "TIMES needs a count and what to repeat" },
        { "times huge", "times 9999999 db 0", "at most 512 bytes" },
        { "bits 32", "bits 32", "only BITS 16" },
        { "include", "%include \"a.asm\"", "%include isn't supported" },
        { "error", "%error stop here", "stop here" },
    };
    int fails = 0;
    for (const Same& c : same) {
        const AsmResult r = assemble(c.src);
        std::string h; char t[4];
        for (u8 b : r.bytes) { snprintf(t, sizeof(t), "%02X", b); h += t; }
        const bool ok = r.ok && h == c.hex;
        if (!ok) fails++;
        printf("%-4s %-16s %s%s%s\n", ok ? "ok" : "FAIL", c.name, h.c_str(), ok ? "" : "  want ", ok ? "" : c.hex);
        for (const AsmDiag& d : r.diags) if (d.error) printf("       line %d: %s\n", d.line + 1, d.text.c_str());
    }
    for (const Bad& c : bad) {
        const AsmResult r = assemble(c.src);
        std::string all;
        for (const AsmDiag& d : r.diags) if (d.error) all += d.text + "  ";
        const bool ok = !r.ok && all.find(c.want) != std::string::npos;
        if (!ok) fails++;
        printf("%-4s %-16s %s\n", ok ? "ok" : "FAIL", c.name, all.c_str());
    }
    printf("\n%d failure(s)\n", fails);
    return fails ? 1 : 0;
}
