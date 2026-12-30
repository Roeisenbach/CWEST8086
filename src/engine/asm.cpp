// =============================================================================
//  8086 assembler -- see asm.h
// =============================================================================
#include <unordered_map>
#include "asm.h"
#include "disasm.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>

namespace cw {
namespace {

// ---------------------------------------------------------------------------
//  Tables (mirroring disasm.cpp)
// ---------------------------------------------------------------------------
const char* const R8 [8] = { "AL","CL","DL","BL","AH","CH","DH","BH" };
const char* const R16[8] = { "AX","CX","DX","BX","SP","BP","SI","DI" };
const char* const SEG4[4] = { "ES","CS","SS","DS" };
const char* const ALU[8] = { "ADD","OR","ADC","SBB","AND","SUB","XOR","CMP" };
const char* const SHF[8] = { "ROL","ROR","RCL","RCR","SHL","SHR","","SAR" };
// condition codes in opcode order 0x70..0x7F, with their common aliases
struct CcName { const char* n; int code; };
const CcName CC[] = {
    {"JO",0},{"JNO",1},{"JB",2},{"JC",2},{"JNAE",2},{"JNB",3},{"JNC",3},{"JAE",3},
    {"JZ",4},{"JE",4},{"JNZ",5},{"JNE",5},{"JBE",6},{"JNA",6},{"JA",7},{"JNBE",7},
    {"JS",8},{"JNS",9},{"JP",10},{"JPE",10},{"JNP",11},{"JPO",11},
    {"JL",12},{"JNGE",12},{"JGE",13},{"JNL",13},{"JLE",14},{"JNG",14},{"JG",15},{"JNLE",15}
};

std::string upper(std::string s) {
    for (char& c : s) c = (char)toupper((unsigned char)c);
    return s;
}
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) ++a;
    while (b > a && isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

int regIndex(const char* const* tbl, int n, const std::string& s) {
    for (int i = 0; i < n; i++) if (s == tbl[i]) return i;
    return -1;
}

// 0x1234 / 1234h / $0FF / 1010b / 0b1010 / 17o / 17q / 10d / 123 / -5 / +7,
// with _ between digits wherever it helps (1010_0101b)
bool parseNumber(const std::string& raw, long long& out) {
    std::string s = trim(raw);
    if (s.empty()) return false;
    int sign = 1;
    size_t i = 0;
    if (s[0] == '-') { sign = -1; i = 1; }
    else if (s[0] == '+') i = 1;
    std::string t = upper(s.substr(i));
    if (t.empty()) return false;
    if (isdigit((unsigned char)t[0]) || t[0] == '$') t.erase(std::remove(t.begin(), t.end(), '_'), t.end());

    int base = 10;
    const bool lead0 = t.size() > 2 && t[0] == '0';
    if (lead0 && t[1] == 'X')                       { base = 16; t = t.substr(2); }
    else if (t.size() > 2 && t[0] == '$' && isdigit((unsigned char)t[1])) { base = 16; t = t.substr(1); }
    else if (t.size() > 1 && t.back() == 'H')       { base = 16; t.pop_back(); }
    else if (t.size() > 1 && (t.back() == 'B' || t.back() == 'Y') &&
             t.find_first_not_of("01") == t.size() - 1) { base = 2; t.pop_back(); }
    else if (t.size() > 1 && (t.back() == 'O' || t.back() == 'Q')) { base = 8; t.pop_back(); }
    else if (t.size() > 1 && t.back() == 'D')       t.pop_back();
    else if (lead0 && (t[1] == 'B' || t[1] == 'Y')) { base = 2;  t = t.substr(2); }
    else if (lead0 && (t[1] == 'O' || t[1] == 'Q')) { base = 8;  t = t.substr(2); }
    else if (lead0 && t[1] == 'H')                  { base = 16; t = t.substr(2); }
    if (t.empty()) return false;

    if (t.size() > 16) return false;
    long long v = 0;
    for (char c : t) {
        int d;
        if (c >= '0' && c <= '9')      d = c - '0';
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        v = v * base + d;
    }
    out = sign * v;
    return true;
}

// ---------------------------------------------------------------------------
//  Operands
// ---------------------------------------------------------------------------
enum class OK { None, Reg8, Reg16, Seg, Imm, Mem, Label };

struct Operand {
    OK   kind = OK::None;
    int  reg = -1;
    long long imm = 0;
    // memory
    bool bx = false, bp = false, si = false, di = false;
    long long disp = 0;
    bool hasDisp = false;
    int  sizeHint = 0;          // operand width: 0 unset, 1 byte, 2 word
    int  dispHint = 0;          // width forced on the displacement itself
    bool isFar = false;         // CALL / JMP through a far pointer
    int  jumpHint = 0;          // JMP SHORT x = 1, JMP NEAR x = 2
    int  farSeg = -1;           // segment half of a SEG:OFF immediate
    std::string label;          // unresolved symbol (branch target or disp)
    bool labelIsDisp = false;
};

struct Parsed {
    std::string mnem;
    Operand a, b;
    int  nOps = 0;
    bool ok = false;
    std::string err;
};

// Split on commas -- not the ones inside [ ], ( ) or a quoted string.
std::vector<std::string> splitOps(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    char quote = 0;
    std::string cur;
    for (char c : s) {
        if (quote) { if (c == quote) quote = 0; cur.push_back(c); continue; }
        if (c == '\'' || c == '"' || c == '`') quote = c;
        if (c == '[' || c == '(' || c == '{') depth++;
        if (c == ']' || c == ')' || c == '}') depth--;
        if (c == ',' && depth <= 0) { out.push_back(trim(cur)); cur.clear(); }
        else cur.push_back(c);
    }
    if (!trim(cur).empty()) out.push_back(trim(cur));
    return out;
}

// A constant expression with no symbols left in it (defined with ExprEval).
bool constExpr(const std::string& text, long long& v);

bool parseMem(const std::string& inner, Operand& o, std::string& err) {
    // BX + SI + byte 0x12   /  0x1234  /  BP - 4
    std::string s = inner;
    for (char& c : s) if (c == '-') c = '-';       // keep as-is; handled per term
    // tokenise into +/- separated terms, keeping the sign
    std::vector<std::pair<int, std::string>> terms;
    std::string cur;
    int sign = 1, paren = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (c == '(') paren++;
        if (c == ')') paren--;
        if ((c == '+' || c == '-') && paren == 0) {
            // "bx - -2", "bx+-2": a sign right after another one
            if (trim(cur).empty() && i > 0) {
                const size_t p = s.find_last_not_of(" \t", i - 1);
                if (p != std::string::npos && (s[p] == '+' || s[p] == '-')) { if (c == '-') sign = -sign; continue; }
            }
            if (!trim(cur).empty()) { terms.push_back({ sign, trim(cur) }); cur.clear(); }
            sign = (c == '-') ? -1 : 1;
        } else cur.push_back(c);
    }
    if (!trim(cur).empty()) terms.push_back({ sign, trim(cur) });

    for (auto& t : terms) {
        std::string u = upper(t.second);
        // an optional size keyword may sit right before the displacement
        if (u.rfind("BYTE ", 0) == 0) { o.dispHint = 1; u = trim(u.substr(5)); }
        else if (u.rfind("WORD ", 0) == 0) { o.dispHint = 2; u = trim(u.substr(5)); }

        const bool baseIdx = (u == "BX" || u == "BP" || u == "SI" || u == "DI");
        if (baseIdx && t.first < 0) {
            err = "a register can't be subtracted in an address: [BX-SI] isn't one";
            return false;
        }
        if      (u == "BX") o.bx = true;
        else if (u == "BP") o.bp = true;
        else if (u == "SI") o.si = true;
        else if (u == "DI") o.di = true;
        else if (regIndex(R8, 8, u) >= 0 || regIndex(R16, 8, u) >= 0 || regIndex(SEG4, 4, u) >= 0) {
            // [AX], [CX+2]: taken for a label before, which quietly made [0]
            err = u + " can't address memory on the 8086 - only BX, BP, SI and DI can: "
                      "[BX], [BP+SI], [DI+4], [1234h]";
            return false;
        }
        else {
            long long v;
            if (u.empty()) { err = "bad memory term: " + t.second; return false; }
            if (parseNumber(u, v)) { o.disp += t.first * v; o.hasDisp = true; }
            else if (constExpr(u, v)) { o.disp += t.first * v; o.hasDisp = true; }   // SIZE*2, (3+4)
            else if (isalpha((unsigned char)u[0]) || u[0] == '_') {
                o.label = u; o.labelIsDisp = true; o.hasDisp = true;
            } else { err = "bad memory term: " + t.second; return false; }
        }
    }
    o.kind = OK::Mem;
    return true;
}

// A leading keyword such as BYTE / WORD / PTR / FAR, whether it is followed by
// whitespace or runs straight into the bracket ("word[bx+3]", "far[bx+si]").
bool eatKeyword(std::string& s, std::string& u, const char* kw) {
    const size_t n = strlen(kw);
    if (u.size() <= n || u.compare(0, n, kw) != 0) return false;
    const char c = u[n];
    if (c != ' ' && c != '\t' && c != '[') return false;
    s = trim(s.substr(n));
    u = upper(s);
    return true;
}

bool parseOperand(const std::string& raw, Operand& o, std::string& err) {
    std::string s = trim(raw);
    if (s.empty()) return false;
    std::string u = upper(s);

    if      (eatKeyword(s, u, "BYTE")) o.sizeHint = 1;
    else if (eatKeyword(s, u, "WORD")) o.sizeHint = 2;
    eatKeyword(s, u, "PTR");
    if      (eatKeyword(s, u, "SHORT")) o.jumpHint = 1;
    else if (eatKeyword(s, u, "NEAR"))  o.jumpHint = 2;
    const bool far = eatKeyword(s, u, "FAR");

    if (!s.empty() && s.front() == '[') {
        const size_t close = s.rfind(']');
        if (close == std::string::npos) { err = "missing ]"; return false; }
        if (!parseMem(s.substr(1, close - 1), o, err)) return false;
        o.isFar = far;
        return true;
    }
    int r;
    if ((r = regIndex(R8, 8, u)) >= 0)  { o.kind = OK::Reg8;  o.reg = r; return true; }
    if ((r = regIndex(R16, 8, u)) >= 0) { o.kind = OK::Reg16; o.reg = r; return true; }
    if ((r = regIndex(SEG4, 4, u)) >= 0){ o.kind = OK::Seg;   o.reg = r; return true; }

    const size_t colon = s.find(':');
    if (colon != std::string::npos) {
        long long sg, of;
        if (parseNumber(s.substr(0, colon), sg) && parseNumber(s.substr(colon + 1), of)) {
            o.kind = OK::Imm; o.imm = of; o.farSeg = (int)sg; o.isFar = true;
            return true;
        }
    }
    long long v;
    if (parseNumber(s, v)) { o.kind = OK::Imm; o.imm = v; return true; }
    if (isalpha((unsigned char)s[0]) || s[0] == '_' || s[0] == '.') {
        o.kind = OK::Label; o.label = u; return true;
    }
    err = "cannot parse operand: " + s;
    return false;
}

// Where the mnemonic stops. "mov[bx], ax" is as legal as "mov [bx], ax", so a
// bracket ends it just like whitespace does.
size_t mnemEnd(const std::string& s) { return s.find_first_of(" \t["); }

Parsed parseInsn(const std::string& text) {
    Parsed p;
    std::string s = trim(text);
    if (s.empty()) return p;
    size_t sp = mnemEnd(s);
    p.mnem = upper(sp == std::string::npos ? s : s.substr(0, sp));
    const std::string rest = (sp == std::string::npos) ? "" : trim(s.substr(sp));
    std::vector<std::string> ops = splitOps(rest);
    if (ops.size() > 2) { p.err = "too many operands"; return p; }
    if (ops.size() >= 1 && !parseOperand(ops[0], p.a, p.err)) return p;
    if (ops.size() >= 2 && !parseOperand(ops[1], p.b, p.err)) return p;
    p.nOps = (int)ops.size();
    p.ok = true;
    return p;
}

// ---------------------------------------------------------------------------
//  Encoding helpers
// ---------------------------------------------------------------------------
struct Enc {
    std::vector<u8> b;
    void u8v(int v)  { b.push_back((u8)(v & 0xFF)); }
    void u16v(int v) { b.push_back((u8)(v & 0xFF)); b.push_back((u8)((v >> 8) & 0xFF)); }
};

bool memRm(const Operand& m, int& rm, int& modOut, int& dispBytes) {
    const bool direct = !m.bx && !m.bp && !m.si && !m.di;
    if (direct) { rm = 6; modOut = 0; dispBytes = 2; return true; }
    if      (m.bx && m.si && !m.bp && !m.di) rm = 0;
    else if (m.bx && m.di && !m.bp && !m.si) rm = 1;
    else if (m.bp && m.si && !m.bx && !m.di) rm = 2;
    else if (m.bp && m.di && !m.bx && !m.si) rm = 3;
    else if (m.si && !m.bx && !m.bp && !m.di) rm = 4;
    else if (m.di && !m.bx && !m.bp && !m.si) rm = 5;
    else if (m.bp && !m.bx && !m.si && !m.di) rm = 6;
    else if (m.bx && !m.bp && !m.si && !m.di) rm = 7;
    else return false;

    const long long d = m.disp;
    if (d == 0 && rm != 6)                 { modOut = 0; dispBytes = 0; }
    else if (d >= -128 && d <= 127)        { modOut = 1; dispBytes = 1; }
    else                                   { modOut = 2; dispBytes = 2; }
    // a size keyword written inside the brackets forces the displacement width,
    // including forcing a zero displacement to actually be emitted
    if (m.dispHint == 1) { modOut = 1; dispBytes = 1; }
    if (m.dispHint == 2) { modOut = 2; dispBytes = 2; }
    return true;
}

// emit modrm (+displacement) for a memory or register r/m operand
bool emitRm(Enc& e, const Operand& rmOp, int reg) {
    if (rmOp.kind == OK::Reg8 || rmOp.kind == OK::Reg16) {
        e.u8v(0xC0 | ((reg & 7) << 3) | (rmOp.reg & 7));
        return true;
    }
    if (rmOp.kind != OK::Mem) return false;
    int rm = 0, mod = 0, db = 0;
    if (!memRm(rmOp, rm, mod, db)) return false;
    e.u8v((mod << 6) | ((reg & 7) << 3) | rm);
    if (db == 1) e.u8v((int)rmOp.disp);
    else if (db == 2) e.u16v((int)rmOp.disp);
    return true;
}

bool isIdent(const std::string& s) {
    if (s.empty()) return false;
    const unsigned char c0 = (unsigned char)s[0];
    if (!isalpha(c0) && c0 != '_' && c0 != '.') return false;
    for (char ch : s) {
        const unsigned char c = (unsigned char)ch;
        if (!isalnum(c) && c != '_' && c != '.') return false;
    }
    return true;
}

// Replace every %define'd identifier in `s` with its value. Purely textual,
// so a value may be a number, a register, a label, a whole memory operand or
// even a complete instruction. Re-run until nothing changes so a define may
// refer to another one; the pass cap stops a self-referencing define.
struct FnDefine { std::vector<std::string> params; std::string body; };
std::string expandDefines(std::string s, const std::map<std::string, std::string>& defs,
                          const std::map<std::string, FnDefine>& fns = std::map<std::string, FnDefine>()) {
    if (defs.empty() && fns.empty()) return s;
    for (int pass = 0; pass < 8; ++pass) {
        std::string out;
        bool changed = false;
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char c0 = (unsigned char)s[i];
            size_t j = i;
            if (c0 == '\'' || c0 == '"' || c0 == '`') {
                // text in quotes is only ever itself
                j = s.find((char)c0, i + 1);
                j = (j == std::string::npos) ? s.size() : j + 1;
                out += s.substr(i, j - i);
            } else if (isdigit(c0)) {
                // a number such as 0FFh is one token, not a digit + identifier
                while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_')) ++j;
                out += s.substr(i, j - i);
            } else if (isalpha(c0) || c0 == '_' || c0 == '.') {
                while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '.')) ++j;
                const std::string tok = s.substr(i, j - i);
                auto it = defs.find(upper(tok));
                auto fn = fns.find(upper(tok));
                size_t open = j;
                while (open < s.size() && (s[open] == ' ' || s[open] == '\t')) ++open;
                if (fn != fns.end() && open < s.size() && s[open] == '(') {
                    // %define NAME(a, b): its arguments, put into its text
                    int depth = 0;
                    size_t close = open;
                    for (; close < s.size(); ++close) {
                        if (s[close] == '(') ++depth;
                        if (s[close] == ')' && --depth == 0) break;
                    }
                    if (close < s.size()) {
                        const std::vector<std::string> args = splitOps(s.substr(open + 1, close - open - 1));
                        std::map<std::string, std::string> sub;
                        for (size_t k = 0; k < fn->second.params.size(); ++k)
                            sub[fn->second.params[k]] = k < args.size() ? args[k] : std::string();
                        // one pass over the body, so an argument is never itself searched
                        const std::string& b = fn->second.body;
                        for (size_t k = 0; k < b.size(); ) {
                            size_t e = k;
                            while (e < b.size() && (isalnum((unsigned char)b[e]) || b[e] == '_' || b[e] == '.')) ++e;
                            if (e == k) { out.push_back(b[k++]); continue; }
                            const std::string w = b.substr(k, e - k);
                            auto si = sub.find(upper(w));
                            out += si != sub.end() ? si->second : w;
                            k = e;
                        }
                        changed = true;
                        i = close + 1;
                        continue;
                    }
                }
                if (it != defs.end()) { out += it->second; changed = true; }
                else out += tok;
            } else {
                out.push_back(s[i]);
                j = i + 1;
            }
            i = j;
        }
        if (!changed || out.size() > 65536) break;     // (a define that keeps growing)
        s = out;
    }
    return s;
}

bool isAcc(const Operand& o, bool wide) {
    return wide ? (o.kind == OK::Reg16 && o.reg == 0) : (o.kind == OK::Reg8 && o.reg == 0);
}
bool isRm(const Operand& o) {
    return o.kind == OK::Mem || o.kind == OK::Reg8 || o.kind == OK::Reg16;
}
// operand width: 1 = byte, 2 = word, 0 = unknown (memory with no hint)
int widthOf(const Operand& o) {
    if (o.kind == OK::Reg8) return 1;
    if (o.kind == OK::Reg16 || o.kind == OK::Seg) return 2;
    if (o.kind == OK::Mem) return o.sizeHint;
    return 0;
}

} // namespace

// ---------------------------------------------------------------------------
//  encodeVariants -- canonical first, then the legal alternatives
// ---------------------------------------------------------------------------
std::vector<std::vector<u8>> encodeVariants(const std::string& insnText, int atOffset) {
    std::vector<std::vector<u8>> out;
    Parsed p = parseInsn(insnText);
    if (!p.ok) return out;
    const std::string& M = p.mnem;
    const Operand& A = p.a;
    const Operand& B = p.b;

    auto push = [&](const Enc& e) {
        if (e.b.empty()) return;
        for (const auto& prev : out) if (prev == e.b) return;
        out.push_back(e.b);
    };

    // Two operands of different widths ("mov al, bx") have no encoding: the
    // width bit would silently reinterpret one of them as the other size.
    if (p.nOps == 2 && A.kind != OK::Seg && B.kind != OK::Seg) {
        const int wa = widthOf(A), wb = widthOf(B);
        if (wa && wb && wa != wb && !(M == "IN" || M == "OUT") &&
            !(B.kind == OK::Reg8 && B.reg == 1 && (M == "ROL" || M == "ROR" || M == "RCL" || M == "RCR" ||
                                                   M == "SHL" || M == "SAL" || M == "SHR" || M == "SAR")))
            return out;
    }

    // ---- virtual opcodes -------------------------------------------------
    if (M == "BRK") { Enc e; e.u8v(0xEB); e.u8v(0x00); push(e); return out; }
    if (M == "NRG") { Enc e; for (int i = 0; i < 4; i++) e.u8v(0x9B); push(e);
                      Enc e2; e2.u8v(0x9B); e2.u8v(0x9B); push(e2); return out; }
    if (M == "WAIT2") { Enc e; e.u8v(0x9B); e.u8v(0x9B); push(e); return out; }

    // ---- segment override prefix (engine refuses it, but it must round-trip) --
    if (p.nOps == 0 && M.size() == 3 && M[2] == ':') {
        static const struct { const char* n; int op; } kSeg[] = {
            {"ES:",0x26},{"CS:",0x2E},{"SS:",0x36},{"DS:",0x3E}
        };
        for (const auto& sg : kSeg)
            if (M == sg.n) { Enc e; e.u8v(sg.op); push(e); return out; }
    }

    // ---- no-operand forms -------------------------------------------------
    struct Simple { const char* m; int op; };
    static const Simple kSimple[] = {
        {"NOP",0x90},{"CBW",0x98},{"CWD",0x99},{"WAIT",0x9B},{"PUSHF",0x9C},{"POPF",0x9D},
        {"SAHF",0x9E},{"LAHF",0x9F},{"MOVSB",0xA4},{"MOVSW",0xA5},{"CMPSB",0xA6},{"CMPSW",0xA7},
        {"STOSB",0xAA},{"STOSW",0xAB},{"LODSB",0xAC},{"LODSW",0xAD},{"SCASB",0xAE},{"SCASW",0xAF},
        {"RET",0xC3},{"RETN",0xC3},{"RETF",0xCB},{"INT3",0xCC},{"INTO",0xCE},{"IRET",0xCF},
        {"XLAT",0xD7},{"XLATB",0xD7},{"HLT",0xF4},{"CMC",0xF5},{"CLC",0xF8},{"STC",0xF9},
        {"CLI",0xFA},{"STI",0xFB},{"CLD",0xFC},{"STD",0xFD},{"LOCK",0xF0},
        {"DAA",0x27},{"DAS",0x2F},{"AAA",0x37},{"AAS",0x3F}
    };
    if (p.nOps == 0) {
        for (const Simple& s : kSimple)
            if (M == s.m) { Enc e; e.u8v(s.op); push(e); return out; }
        if (M == "AAM") { Enc e; e.u8v(0xD4); e.u8v(0x0A); push(e); return out; }
        if (M == "AAD") { Enc e; e.u8v(0xD5); e.u8v(0x0A); push(e); return out; }
    }
    if (p.nOps == 1 && M == "ESC" && A.kind == OK::Imm) {
        Enc e; e.u8v((int)A.imm); push(e); return out;
    }
    if (p.nOps == 1 && (M == "AAM" || M == "AAD") && A.kind == OK::Imm) {
        Enc e; e.u8v(M == "AAM" ? 0xD4 : 0xD5); e.u8v((int)A.imm); push(e); return out;
    }
    if (p.nOps == 0) {
    }
    if (p.nOps == 1 && (M == "RET" || M == "RETN") && A.kind == OK::Imm) {
        Enc e; e.u8v(0xC2); e.u16v((int)A.imm); push(e); return out;
    }
    if (p.nOps == 1 && M == "RETF" && A.kind == OK::Imm) {
        Enc e; e.u8v(0xCA); e.u16v((int)A.imm); push(e); return out;
    }
    if (p.nOps == 1 && M == "INT" && A.kind == OK::Imm) {
        Enc e; e.u8v(0xCD); e.u8v((int)A.imm); push(e); return out;
    }

    // ---- string-op prefixes ----------------------------------------------
    if ((M == "REP" || M == "REPE" || M == "REPZ" || M == "REPNE" || M == "REPNZ") && p.nOps == 1
        && A.kind == OK::Label) {
        static const struct { const char* m; int op; } sops[] = {
            {"MOVSB",0xA4},{"MOVSW",0xA5},{"CMPSB",0xA6},{"CMPSW",0xA7},
            {"STOSB",0xAA},{"STOSW",0xAB},{"LODSB",0xAC},{"LODSW",0xAD},
            {"SCASB",0xAE},{"SCASW",0xAF}
        };
        const int pre = (M == "REPNE" || M == "REPNZ") ? 0xF2 : 0xF3;
        for (const auto& s : sops)
            if (A.label == s.m) { Enc e; e.u8v(pre); e.u8v(s.op); push(e); return out; }
    }

    // ---- ALU group --------------------------------------------------------
    for (int aluOp = 0; aluOp < 8; aluOp++) {
        if (M != ALU[aluOp]) continue;
        if (p.nOps != 2) return out;
        const int w = widthOf(A) ? widthOf(A) : widthOf(B);
        const bool wide = (w == 2);

        // reg <- r/m and r/m <- reg
        if (isRm(A) && (B.kind == OK::Reg8 || B.kind == OK::Reg16)) {
            Enc e; e.u8v((aluOp << 3) | (wide ? 1 : 0));
            if (emitRm(e, A, B.reg)) push(e);
        }
        if ((A.kind == OK::Reg8 || A.kind == OK::Reg16) && isRm(B)) {
            Enc e; e.u8v((aluOp << 3) | (wide ? 3 : 2));
            if (emitRm(e, B, A.reg)) push(e);
        }
        if (B.kind == OK::Imm) {
            // accumulator short form
            if (isAcc(A, wide)) {
                Enc e; e.u8v((aluOp << 3) | (wide ? 5 : 4));
                if (wide) e.u16v((int)B.imm); else e.u8v((int)B.imm);
                push(e);
            }
            // sign-extended byte immediate (word operands only)
            // An explicit WORD before the immediate forces the long spelling.
            const s16 v16 = (s16)B.imm;
            if (wide && (s16)(s8)v16 == v16 && B.sizeHint != 2) {
                Enc e; e.u8v(0x83);
                if (emitRm(e, A, aluOp)) { e.u8v((int)(s8)v16); push(e); }
            }
            { Enc e; e.u8v(wide ? 0x81 : 0x80);
              if (emitRm(e, A, aluOp)) {
                  if (wide) e.u16v((int)B.imm); else e.u8v((int)B.imm);
                  push(e);
              } }
            if (!wide) {   // 0x82 is an undocumented alias of 0x80
                Enc e; e.u8v(0x82);
                if (emitRm(e, A, aluOp)) { e.u8v((int)B.imm); push(e); }
            }
        }
        return out;
    }

    // ---- MOV --------------------------------------------------------------
    if (M == "MOV" && p.nOps == 2) {
        const int w = widthOf(A) ? widthOf(A) : widthOf(B);
        const bool wide = (w == 2);
        if (A.kind == OK::Seg && isRm(B)) { Enc e; e.u8v(0x8E); if (emitRm(e, B, A.reg)) push(e);
            Enc e2; e2.u8v(0x8E); if (emitRm(e2, B, A.reg + 4)) push(e2); return out; }
        if (isRm(A) && B.kind == OK::Seg) { Enc e; e.u8v(0x8C); if (emitRm(e, A, B.reg)) push(e);
            Enc e2; e2.u8v(0x8C); if (emitRm(e2, A, B.reg + 4)) push(e2); return out; }

        // accumulator <-> direct address
        if (isAcc(A, wide) && B.kind == OK::Mem && !B.bx && !B.bp && !B.si && !B.di && B.label.empty()) {
            Enc e; e.u8v(wide ? 0xA1 : 0xA0); e.u16v((int)B.disp); push(e);
        }
        if (A.kind == OK::Mem && !A.bx && !A.bp && !A.si && !A.di && A.label.empty() && isAcc(B, wide)) {
            Enc e; e.u8v(wide ? 0xA3 : 0xA2); e.u16v((int)A.disp); push(e);
        }
        if (isRm(A) && (B.kind == OK::Reg8 || B.kind == OK::Reg16)) {
            Enc e; e.u8v(wide ? 0x89 : 0x88); if (emitRm(e, A, B.reg)) push(e);
        }
        if ((A.kind == OK::Reg8 || A.kind == OK::Reg16) && isRm(B)) {
            Enc e; e.u8v(wide ? 0x8B : 0x8A); if (emitRm(e, B, A.reg)) push(e);
        }
        if (B.kind == OK::Imm) {
            if (A.kind == OK::Reg8)  { Enc e; e.u8v(0xB0 + A.reg); e.u8v((int)B.imm); push(e); }
            if (A.kind == OK::Reg16) { Enc e; e.u8v(0xB8 + A.reg); e.u16v((int)B.imm); push(e); }
            // C6/C7 ignore the reg field, so all eight spellings are legal
            for (int r = 0; r < 8; r++) {
                Enc e; e.u8v(wide ? 0xC7 : 0xC6);
                if (!emitRm(e, A, r)) break;
                if (wide) e.u16v((int)B.imm); else e.u8v((int)B.imm);
                push(e);
            }
        }
        return out;
    }

    // ---- one-operand r/m groups ------------------------------------------
    struct Grp { const char* m; int op8, op16, reg; };
    static const Grp kFE[] = { {"INC",0xFE,0xFF,0}, {"DEC",0xFE,0xFF,1} };
    for (const Grp& gp : kFE) {
        if (M != gp.m || p.nOps != 1) continue;
        if (A.kind == OK::Reg16) { Enc e; e.u8v((gp.reg == 0 ? 0x40 : 0x48) + A.reg); push(e); }
        const bool wide = widthOf(A) == 2;
        Enc e; e.u8v(wide ? gp.op16 : gp.op8);
        if (emitRm(e, A, gp.reg)) push(e);
        return out;
    }
    if ((M == "PUSH" || M == "POP") && p.nOps == 1) {
        const bool isPush = (M == "PUSH");
        if (A.kind == OK::Reg16) { Enc e; e.u8v((isPush ? 0x50 : 0x58) + A.reg); push(e); }
        if (A.kind == OK::Seg) {
            static const int pushSeg[4] = { 0x06, 0x0E, 0x16, 0x1E };
            static const int popSeg [4] = { 0x07, -1,   0x17, 0x1F };
            const int op = isPush ? pushSeg[A.reg] : popSeg[A.reg];
            if (op >= 0) { Enc e; e.u8v(op); push(e); }
        }
        if (A.kind == OK::Mem) {
            if (isPush) { Enc e; e.u8v(0xFF); if (emitRm(e, A, 6)) push(e); }
            else for (int r = 0; r < 8; r++) {   // 8F ignores the reg field
                Enc e; e.u8v(0x8F); if (!emitRm(e, A, r)) break; push(e);
            }
        }
        return out;
    }
    struct G3 { const char* m; int reg; };
    static const G3 kF6[] = { {"TEST",0},{"NOT",2},{"NEG",3},{"MUL",4},{"IMUL",5},{"DIV",6},{"IDIV",7} };
    for (const G3& gp : kF6) {
        if (M != gp.m) continue;
        const bool wide = (widthOf(A) ? widthOf(A) : widthOf(B)) == 2;
        if (gp.reg == 0) {                       // TEST has its own forms
            if (p.nOps != 2) return out;
            if (B.kind == OK::Imm) {
                if (isAcc(A, wide)) { Enc e; e.u8v(wide ? 0xA9 : 0xA8);
                    if (wide) e.u16v((int)B.imm); else e.u8v((int)B.imm); push(e); }
                Enc e; e.u8v(wide ? 0xF7 : 0xF6);
                if (emitRm(e, A, 0)) { if (wide) e.u16v((int)B.imm); else e.u8v((int)B.imm); push(e); }
                return out;
            }
            if (isRm(A) && (B.kind == OK::Reg8 || B.kind == OK::Reg16)) {
                Enc e; e.u8v(wide ? 0x85 : 0x84); if (emitRm(e, A, B.reg)) push(e);
            }
            if ((A.kind == OK::Reg8 || A.kind == OK::Reg16) && isRm(B)) {
                Enc e; e.u8v(wide ? 0x85 : 0x84); if (emitRm(e, B, A.reg)) push(e);
            }
            return out;
        }
        if (p.nOps != 1) return out;
        Enc e; e.u8v(wide ? 0xF7 : 0xF6);
        if (emitRm(e, A, gp.reg)) push(e);
        return out;
    }

    // ---- XCHG -------------------------------------------------------------
    if (M == "XCHG" && p.nOps == 2) {
        const bool wide = (widthOf(A) ? widthOf(A) : widthOf(B)) == 2;
        if (A.kind == OK::Reg16 && isAcc(B, true)) { Enc e; e.u8v(0x90 + A.reg); push(e); }
        if (B.kind == OK::Reg16 && isAcc(A, true)) { Enc e; e.u8v(0x90 + B.reg); push(e); }
        if ((A.kind == OK::Reg8 || A.kind == OK::Reg16) && isRm(B)) {
            Enc e; e.u8v(wide ? 0x87 : 0x86); if (emitRm(e, B, A.reg)) push(e);
        }
        if (isRm(A) && (B.kind == OK::Reg8 || B.kind == OK::Reg16)) {
            Enc e; e.u8v(wide ? 0x87 : 0x86); if (emitRm(e, A, B.reg)) push(e);
        }
        return out;
    }

    // ---- LEA / LES / LDS --------------------------------------------------
    if ((M == "LEA" || M == "LES" || M == "LDS") && p.nOps == 2 &&
        A.kind == OK::Reg16 && B.kind == OK::Mem) {
        Enc e; e.u8v(M == "LEA" ? 0x8D : (M == "LES" ? 0xC4 : 0xC5));
        if (emitRm(e, B, A.reg)) push(e);
        return out;
    }

    // ---- shifts -----------------------------------------------------------
    for (int sh = 0; sh < 8; sh++) {
        // SAL is SHL by another name
        if (sh == 6 || (M != SHF[sh] && !(sh == 4 && M == "SAL"))) continue;
        if (p.nOps != 2) return out;
        const bool wide = widthOf(A) == 2;
        const bool byCl = (B.kind == OK::Reg8 && B.reg == 1);
        const bool byOne = (B.kind == OK::Imm && B.imm == 1);
        if (!byCl && !byOne) return out;
        Enc e; e.u8v((byCl ? 0xD2 : 0xD0) + (wide ? 1 : 0));
        if (emitRm(e, A, sh)) push(e);
        return out;
    }

    // ---- branches ---------------------------------------------------------
    auto rel8 = [&](int op, long long target) {
        const long long d = target - (atOffset + 2);
        if (d < -128 || d > 127) return;
        Enc e; e.u8v(op); e.u8v((int)d); push(e);
    };
    for (const CcName& cc : CC) {
        if (M != cc.n || p.nOps != 1 || A.kind != OK::Imm || A.jumpHint == 2) continue;
        rel8(0x70 + cc.code, A.imm);
        return out;
    }
    static const struct { const char* m; int op; } kLoop[] = {
        {"LOOPNZ",0xE0},{"LOOPNE",0xE0},{"LOOPZ",0xE1},{"LOOPE",0xE1},{"LOOP",0xE2},{"JCXZ",0xE3}
    };
    for (const auto& l : kLoop) {
        if (M != l.m || p.nOps != 1 || A.kind != OK::Imm) continue;
        rel8(l.op, A.imm);
        return out;
    }
    if (M == "JMP" && p.nOps == 1) {
        if (A.kind == OK::Imm && A.farSeg >= 0) {
            Enc e; e.u8v(0xEA); e.u16v((int)A.imm); e.u16v(A.farSeg); push(e); return out;
        }
        if (A.kind == OK::Imm) {
            // SHORT keeps only the 2-byte form, NEAR only the 3-byte one
            if (A.jumpHint != 2) rel8(0xEB, A.imm);
            if (A.jumpHint != 1) {
                const long long d = A.imm - (atOffset + 3);
                Enc e; e.u8v(0xE9); e.u16v((int)d); push(e);
            }
            return out;
        }
        if (A.kind == OK::Mem)   { Enc e; e.u8v(0xFF); if (emitRm(e, A, A.isFar ? 5 : 4)) push(e); return out; }
        if (A.kind == OK::Reg16) { Enc e; e.u8v(0xFF); if (emitRm(e, A, 4)) push(e); return out; }
    }
    if (M == "CALL" && p.nOps == 1) {
        if (A.kind == OK::Imm && A.farSeg >= 0) {
            Enc e; e.u8v(0x9A); e.u16v((int)A.imm); e.u16v(A.farSeg); push(e); return out;
        }
        if (A.kind == OK::Imm) {
            const long long d = A.imm - (atOffset + 3);
            Enc e; e.u8v(0xE8); e.u16v((int)d); push(e);
            return out;
        }
        if (isRm(A)) { Enc e; e.u8v(0xFF); if (emitRm(e, A, A.isFar ? 3 : 2)) push(e); return out; }
    }

    // ---- IN / OUT ---------------------------------------------------------
    if (M == "IN" && p.nOps == 2) {
        const bool wide = (A.kind == OK::Reg16);
        if (B.kind == OK::Imm) { Enc e; e.u8v(wide ? 0xE5 : 0xE4); e.u8v((int)B.imm); push(e); }
        else                   { Enc e; e.u8v(wide ? 0xED : 0xEC); push(e); }
        return out;
    }
    if (M == "OUT" && p.nOps == 2) {
        const bool wide = (B.kind == OK::Reg16);
        if (A.kind == OK::Imm) { Enc e; e.u8v(wide ? 0xE7 : 0xE6); e.u8v((int)A.imm); push(e); }
        else                   { Enc e; e.u8v(wide ? 0xEF : 0xEE); push(e); }
        return out;
    }

    return out;
}

// ---------------------------------------------------------------------------
//  Diagnostics -- why a line has no encoding, in terms of the rule it broke and
//  the form the instruction does take; and the warnings for lines that do
//  assemble but will not behave the way they read.
// ---------------------------------------------------------------------------
namespace {

bool inList(const std::string& m, const char* const* list) {
    for (; *list; ++list) if (m == *list) return true;
    return false;
}

const char* const kAluNames[]   = { "ADD","OR","ADC","SBB","AND","SUB","XOR","CMP", nullptr };
const char* const kShiftNames[] = { "ROL","ROR","RCL","RCR","SHL","SAL","SHR","SAR", nullptr };
const char* const kOneOpNames[] = { "INC","DEC","NOT","NEG","MUL","IMUL","DIV","IDIV", nullptr };
const char* const kLoopNames[]  = { "LOOP","LOOPZ","LOOPE","LOOPNZ","LOOPNE","JCXZ", nullptr };
const char* const kStringOps[]  = { "MOVSB","MOVSW","CMPSB","CMPSW","STOSB","STOSW","LODSB","LODSW",
                                    "SCASB","SCASW", nullptr };
const char* const kNoOperand[]  = { "NOP","CBW","CWD","WAIT","PUSHF","POPF","SAHF","LAHF","MOVSB","MOVSW",
                                    "CMPSB","CMPSW","STOSB","STOSW","LODSB","LODSW","SCASB","SCASW",
                                    "INT3","INTO","IRET","XLAT","XLATB","HLT","CMC","CLC","STC","CLI",
                                    "STI","CLD","STD","LOCK","DAA","DAS","AAA","AAS","BRK","NRG", nullptr };
const char* const kOther[]      = { "MOV","TEST","XCHG","PUSH","POP","LEA","LES","LDS","JMP","CALL",
                                    "RET","RETN","RETF","INT","IN","OUT","ESC","AAM","AAD","REP","REPE",
                                    "REPZ","REPNE","REPNZ", nullptr };

bool isJcc(const std::string& m) {
    for (const CcName& c : CC) if (m == c.n) return true;
    return false;
}

bool knownMnemonic(const std::string& m) {
    return inList(m, kAluNames) || inList(m, kShiftNames) || inList(m, kOneOpNames) ||
           inList(m, kLoopNames) || inList(m, kNoOperand) || inList(m, kOther) || isJcc(m);
}

// The forms an instruction takes, the way a reference card puts them.
std::string usageOf(const std::string& m) {
    if (m == "MOV")  return "MOV reg/mem, reg/mem/imm (not mem, mem) | MOV seg, reg16/mem | MOV reg16/mem, seg";
    if (inList(m, kAluNames)) return m + " reg/mem, reg/mem/imm (not mem, mem)";
    if (m == "TEST") return "TEST reg/mem, reg/imm";
    if (m == "XCHG") return "XCHG reg, reg/mem";
    if (inList(m, kOneOpNames)) return m + " reg/mem (memory needs BYTE or WORD)";
    if (m == "PUSH") return "PUSH reg16 / seg / WORD [mem]";
    if (m == "POP")  return "POP reg16 / seg (not CS) / WORD [mem]";
    if (inList(m, kShiftNames)) return m + " reg/mem, 1 | " + m + " reg/mem, CL";
    if (isJcc(m) || inList(m, kLoopNames)) return m + " label (short: -128..+127 bytes away)";
    if (m == "JMP")  return "JMP label | JMP reg16 / [mem] | JMP FAR [mem] | JMP seg:off";
    if (m == "CALL") return "CALL label | CALL reg16 / [mem] | CALL FAR [mem] | CALL seg:off";
    if (m == "LEA" || m == "LES" || m == "LDS") return m + " reg16, [mem]";
    if (m == "INT")  return "INT n (0..255; CodeGuru's are INT 86h and INT 87h)";
    if (m == "RET" || m == "RETN" || m == "RETF") return m + " | " + m + " n";
    if (m == "IN")   return "IN AL/AX, imm8 | IN AL/AX, DX";
    if (m == "OUT")  return "OUT imm8, AL/AX | OUT DX, AL/AX";
    if (m.rfind("REP", 0) == 0) return m + " MOVSB / STOSW / CMPSB / ... (one string instruction)";
    if (inList(m, kNoOperand)) return m + " (no operands)";
    return m;
}

std::string regName(const Operand& o) {
    if (o.kind == OK::Reg8)  return R8[o.reg & 7];
    if (o.kind == OK::Reg16) return R16[o.reg & 7];
    if (o.kind == OK::Seg)   return SEG4[o.reg & 3];
    return "";
}

int editDistance(const std::string& a, const std::string& b) {
    std::vector<int> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = (int)j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = (int)i;
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({ prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1) });
        prev.swap(cur);
    }
    int d = prev[b.size()];
    // two letters swapped ("MVO") is one slip, not two
    if (a.size() == b.size()) {
        int diff = 0; size_t at = 0;
        for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) { if (!diff) at = i; ++diff; }
        if (diff == 2 && at + 1 < a.size() && a[at] == b[at + 1] && a[at + 1] == b[at]) d = 1;
    }
    return d;
}

std::string closestMnemonic(const std::string& m) {
    std::string best;
    int bestD = 3;
    auto consider = [&](const char* const* list) {
        for (; *list; ++list) { const int d = editDistance(m, *list); if (d < bestD) { bestD = d; best = *list; } }
    };
    consider(kAluNames); consider(kShiftNames); consider(kOneOpNames); consider(kLoopNames);
    consider(kNoOperand); consider(kOther);
    for (const CcName& c : CC) { const int d = editDistance(m, c.n); if (d < bestD) { bestD = d; best = c.n; } }
    return (m.size() >= 2) ? best : std::string();
}

// The CPU an instruction (or register) first appeared on, when it is not the 8086.
const char* laterCpu(const std::string& m) {
    static const char* const k186[] = { "PUSHA","POPA","ENTER","LEAVE","BOUND","INS","INSB","INSW",
                                        "OUTS","OUTSB","OUTSW", nullptr };
    static const char* const k286[] = { "ARPL","CLTS","LAR","LSL","LGDT","LIDT","LLDT","LMSW","LTR","SGDT",
                                        "SIDT","SLDT","SMSW","STR","VERR","VERW", nullptr };
    static const char* const k386[] = { "MOVZX","MOVSX","BSF","BSR","BT","BTC","BTR","BTS","SHLD","SHRD",
                                        "CWDE","CDQ","PUSHAD","POPAD","PUSHFD","POPFD","IRETD","JECXZ",
                                        "LOOPD","LFS","LGS","LSS","MOVSD","CMPSD","STOSD","LODSD","SCASD",
                                        "INSD","OUTSD", nullptr };
    static const char* const k486[] = { "BSWAP","XADD","CMPXCHG","INVD","WBINVD","INVLPG", nullptr };
    static const char* const kP5[]  = { "CPUID","RDTSC","RDMSR","WRMSR","CMPXCHG8B","SYSENTER","SYSEXIT",
                                        "SYSCALL","SYSRET","UD2","RDPMC", nullptr };
    if (inList(m, k186)) return "the 80186";
    if (inList(m, k286)) return "the 80286";
    if (inList(m, k386) || (m.size() > 3 && m.compare(0, 3, "SET") == 0)) return "the 386";
    if (inList(m, k486)) return "the 486";
    if (inList(m, kP5) || (m.size() > 4 && m.compare(0, 4, "CMOV") == 0)) return "the Pentium";
    return nullptr;
}

// Code written for something other than this 8086: 32-bit registers, later
// CPUs' instructions, the FPU, another assembler's directives. Checked before
// symbols are looked up, so "mov eax, 1" says why rather than "unknown: eax".
std::string foreignReason(const std::string& text) {
    const std::string t = trim(text);
    const std::string U = upper(t);
    const size_t sp = mnemEnd(t);
    const std::string M = upper(sp == std::string::npos ? t : t.substr(0, sp));
    {
        static const char* const k32[] = { "EAX","EBX","ECX","EDX","ESI","EDI","ESP","EBP", nullptr };
        std::string tok;
        for (size_t i = (sp == std::string::npos ? t.size() : sp); i <= U.size(); ++i) {
            const char c = i < U.size() ? U[i] : ' ';
            if (isalnum((unsigned char)c)) { tok.push_back(c); continue; }
            if (inList(tok, k32))
                return tok + " is a 32-bit register (386 and later) - the 8086 has only " + tok.substr(1);
            if (tok == "FS" || tok == "GS")
                return tok + " arrived with the 386 - the 8086's segment registers are ES, CS, SS and DS";
            tok.clear();
        }
    }
    if (const char* cpu = laterCpu(M)) {
        std::string hint;
        if (M == "PUSHA" || M == "POPA") hint = " - push or pop the registers one by one";
        if (M == "MOVZX") hint = " - MOV the byte into the low half and zero the high half (MOV AH, 0)";
        if (M == "LEAVE") hint = " - MOV SP, BP / POP BP";
        return M + " is an instruction of " + cpu + ", not the 8086 - CodeGuru runs 8086 code only" + hint;
    }
    if (M.size() > 1 && M[0] == 'F' && (M == "FLD" || M == "FST" || M == "FSTP" || M == "FADD" ||
        M == "FSUB" || M == "FMUL" || M == "FDIV" || M == "FILD" || M == "FIST" || M == "FINIT" ||
        M == "FWAIT" || M == "FXCH" || M == "FCOM"))
        return M + " is an x87 floating-point instruction - CodeGuru's 8086 has no FPU";
    static const char* const kDirectives[] = { "DT","DO","DY","INCBIN","INCLUDE","MACRO","ENDM","STRUC",
                                               "ENDSTRUC","ISTRUC","IEND","AT","COMMON","EXTERN","EXTRN", nullptr };
    if (inList(M, kDirectives))
        return M + " is an assembler directive this assembler doesn't have - it knows DB, DW, DD, DQ, RESB, RESW, "
                   "RESD, TIMES, ALIGN, EQU, ORG and %define, %assign, %macro, %rep, %if";
    if (M.rfind("REP", 0) == 0 && sp != std::string::npos) {
        const std::string op = upper(trim(t.substr(sp)));
        if (knownMnemonic(op) && !inList(op, kStringOps))
            return M + " repeats a string instruction only (MOVSB, STOSW, CMPSB, ...) - not " + op;
    }
    if (!knownMnemonic(M)) {
        const std::string near = closestMnemonic(M);
        return "unknown instruction: " + M + (near.empty() ? std::string() : " - did you mean " + near + "?");
    }
    return std::string();
}

std::string explainFailure(const std::string& text, int at) {
    const std::string t = trim(text);
    const size_t sp = mnemEnd(t);
    const std::string M = upper(sp == std::string::npos ? t : t.substr(0, sp));
    {
        const std::string why = foreignReason(t);
        if (!why.empty()) return why;
    }

    Parsed p = parseInsn(t);
    if (!p.ok) {
        if (p.err == "too many operands")
            return "too many operands - an 8086 instruction takes at most two: " + usageOf(M);
        return p.err.empty() ? ("can't read the operands of " + M) : p.err;
    }

    const Operand& A = p.a;
    const Operand& B = p.b;
    const std::string use = usageOf(M);
    auto badAddress = [](const Operand& o) {
        if (o.kind != OK::Mem) return false;
        int rm, mod, db;
        return !memRm(o, rm, mod, db);
    };
    if (badAddress(A) || badAddress(B))
        return "not an 8086 address - it can add one of BX / BP, one of SI / DI and a number: "
               "[BX+SI+4], [BP-2], [DI], [1234h] (no [BX+BP], no [SI+DI])";

    // ---- no operands ----------------------------------------------------
    if (inList(M, kNoOperand) && p.nOps > 0) {
        if (inList(M, kStringOps))
            return M + " takes no operands - it always works on DS:SI and ES:DI (and AL/AX)";
        return M + " takes no operands";
    }

    // ---- two-operand data instructions -----------------------------------
    const bool isData = (M == "MOV" || M == "TEST" || M == "XCHG" || inList(M, kAluNames));
    if (isData) {
        if (p.nOps != 2) return M + " takes two operands: " + use;
        if (A.kind == OK::Imm)
            return "the first operand is where " + M + " puts its result, so it can't be a number: " + use;
        if (A.kind == OK::Mem && B.kind == OK::Mem)
            return "memory to memory isn't possible on the 8086 - go through a register "
                   "(MOV AX, [SI] / MOV [DI], AX)";
        const int wa = widthOf(A), wb = widthOf(B);
        if (A.kind != OK::Seg && B.kind != OK::Seg && wa && wb && wa != wb)
            return "operand sizes differ: " + (regName(A).empty() ? std::string("the memory operand") : regName(A)) +
                   " is " + (wa == 1 ? "8" : "16") + "-bit, " +
                   (regName(B).empty() ? std::string("the memory operand") : regName(B)) +
                   " is " + (wb == 1 ? "8" : "16") + "-bit";
        if (A.kind == OK::Seg || B.kind == OK::Seg) {
            if (M != "MOV") return M + " can't use a segment register - only MOV, PUSH and POP can";
            if (A.kind == OK::Seg && B.kind == OK::Seg)
                return "no MOV from one segment register to another - go through a general register "
                       "(MOV AX, " + regName(B) + " / MOV " + regName(A) + ", AX)";
            if (A.kind == OK::Seg && B.kind == OK::Imm)
                return "no MOV of a number into a segment register - MOV AX, " + trim(t.substr(t.rfind(',') + 1)) +
                       " / MOV " + regName(A) + ", AX";
            if ((A.kind == OK::Seg && B.kind == OK::Reg8) || (B.kind == OK::Seg && A.kind == OK::Reg8))
                return "segment registers are 16-bit - use a 16-bit register";
        }
        if (M == "XCHG" && (B.kind == OK::Imm))
            return "XCHG swaps two places, so neither can be a number: " + use;
        if (M == "XCHG" && A.kind == OK::Mem && B.kind == OK::Mem)
            return "XCHG can't swap two memory operands: " + use;
        if (M == "TEST" && B.kind == OK::Mem && A.kind == OK::Mem)
            return "TEST can't compare two memory operands: " + use;
        if (B.kind == OK::Imm && A.kind == OK::Mem && A.sizeHint == 0)
            return "the size is unknown - write BYTE [...] or WORD [...] so " + M +
                   " knows whether it works on a byte or a word";
        if (A.kind == OK::Label || B.kind == OK::Label)
            return "'" + (A.kind == OK::Label ? A.label : B.label) +
                   "' isn't a register, memory or a number here: " + use;
        return "these operands don't fit " + M + ": " + use;
    }

    // ---- one-operand groups -----------------------------------------------
    if (inList(M, kOneOpNames)) {
        if (M == "IMUL" && p.nOps >= 2)
            return "IMUL with more than one operand is the 80186 - on the 8086 it is IMUL reg/mem "
                   "(AX = AL * operand, or DX:AX = AX * operand)";
        if (p.nOps != 1) return M + " takes one operand: " + use;
        if (A.kind == OK::Imm)
            return (M == "MUL" || M == "IMUL" || M == "DIV" || M == "IDIV")
                ? M + " works on AL/AX with a register or memory, not a number - MOV it into a register first"
                : M + " needs a register or memory, not a number";
        if (A.kind == OK::Seg) return M + " can't use a segment register";
        if (A.kind == OK::Mem && A.sizeHint == 0)
            return "the size is unknown - write " + M + " BYTE [...] or " + M + " WORD [...]";
        return use;
    }

    // ---- PUSH / POP ---------------------------------------------------------
    if (M == "PUSH" || M == "POP") {
        if (p.nOps != 1) return M + " takes one operand - one " + M + " per line: " + use;
        if (A.kind == OK::Imm)
            return M == "PUSH" ? "PUSH of a number is the 80186 - on the 8086: MOV AX, n / PUSH AX"
                               : "POP needs somewhere to put the word, not a number: " + use;
        if (A.kind == OK::Reg8) return M + " moves 16-bit words - " + regName(A) + " is 8-bit; use " +
                                       std::string(R16[A.reg & 3]);
        if (M == "POP" && A.kind == OK::Seg && A.reg == 1)
            return "POP CS isn't an 8086 instruction - CS changes with a far JMP, CALL or RETF";
        if (A.kind == OK::Mem && A.sizeHint == 1) return M + " moves words, not bytes: " + use;
        return use;
    }

    // ---- shifts ---------------------------------------------------------------
    if (inList(M, kShiftNames)) {
        if (p.nOps == 1) return M + " needs a count: " + M + " " + trim(t.substr(sp)) + ", 1  or  " + M + " " +
                                trim(t.substr(sp)) + ", CL";
        if (p.nOps != 2) return use;
        if (A.kind == OK::Imm) return "the first operand is what gets shifted, so it can't be a number: " + use;
        if (B.kind == OK::Imm && B.imm != 1)
            return "shifting by " + std::to_string(B.imm) + " in one go is the 80186 - on the 8086 shift by 1, "
                   "or put the count in CL: MOV CL, " + std::to_string(B.imm) + " / " + M + " " +
                   trim(t.substr(sp, t.find(',') - sp)) + ", CL";
        if (B.kind != OK::Imm && !(B.kind == OK::Reg8 && B.reg == 1))
            return "the count must be 1 or CL: " + use;
        if (A.kind == OK::Mem && A.sizeHint == 0)
            return "the size is unknown - write " + M + " BYTE [...] or " + M + " WORD [...]";
        if (A.kind == OK::Seg) return M + " can't shift a segment register";
        return use;
    }

    // ---- branches -------------------------------------------------------------
    if (isJcc(M) || inList(M, kLoopNames)) {
        if (p.nOps != 1) return M + " takes one target: " + use;
        if (A.kind == OK::Imm && A.jumpHint == 2)
            return "a NEAR conditional jump is the 386 - on the 8086 conditional jumps are short only";
        if (A.kind == OK::Imm) {
            const long long d = A.imm - (at + 2);
            if (d < -128 || d > 127) {
                std::string inv;
                if (isJcc(M)) {
                    // the opposite condition jumps over a JMP that can reach
                    for (const CcName& c : CC) if (c.n == M) {
                        for (const CcName& o : CC) if (o.code == (c.code ^ 1)) { inv = o.n; break; }
                        break;
                    }
                    return M + " reaches only -128..+127 bytes; the target is " + std::to_string(d) +
                           " away. Jump over a JMP instead: " + inv + " skip / JMP target / skip:";
                }
                return M + " reaches only -128..+127 bytes; the target is " + std::to_string(d) +
                       " away. Use DEC CX / JNZ over a JMP, or move the loop closer";
            }
        }
        if (A.kind != OK::Imm) return M + " goes to a label or an address, not through a register or memory: " + use;
        return use;
    }
    if (M == "JMP" || M == "CALL") {
        if (p.nOps != 1) return M + " takes one target: " + use;
        if (A.kind == OK::Reg8) return M + " through a register needs a 16-bit one: " + use;
        if (A.kind == OK::Seg) return M + " can't go through a segment register: " + use;
        if (M == "JMP" && A.kind == OK::Imm && A.jumpHint == 1) {
            const long long d = A.imm - (at + 2);
            return "JMP SHORT reaches only -128..+127 bytes; the target is " + std::to_string(d) +
                   " away - drop SHORT";
        }
        return use;
    }
    if (M == "LEA" || M == "LES" || M == "LDS") {
        if (p.nOps != 2) return M + " takes two operands: " + use;
        if (A.kind != OK::Reg16) return M + " loads a 16-bit general register: " + use;
        if (B.kind != OK::Mem)
            return "the second operand of " + M + " must be memory in brackets - " + M + " " + regName(A) +
                   ", [label] or " + M + " " + regName(A) + ", [BX+4]";
        return use;
    }
    if (M == "INT") {
        if (p.nOps != 1 || A.kind != OK::Imm) return use;
        if (A.imm < 0 || A.imm > 255) return "an interrupt number is 0..255: " + use;
        return use;
    }
    if (M.rfind("REP", 0) == 0) {
        if (p.nOps == 0) return M + " needs its string instruction on the same line: " + use;
        return M + " repeats a string instruction only: " + use;
    }
    if (M == "IN" || M == "OUT") return "operands don't fit: " + use;
    return "can't assemble " + t + " - " + use;
}

// A line that assembles but will not do what it reads like: an immediate or a
// displacement cut down to fit, or an opcode CodeGuru's engine refuses.
std::string lineWarning(const std::string& text, const std::vector<u8>& bytes) {
    Parsed p = parseInsn(text);
    if (p.ok && p.nOps == 2 && p.b.kind == OK::Imm && p.b.farSeg < 0) {
        const int w = widthOf(p.a);
        const long long v = p.b.imm;
        char cut[16];
        if (w == 1 && (v < -128 || v > 255)) {
            snprintf(cut, sizeof(cut), "0x%02X", (unsigned)(v & 0xFF));
            return std::to_string(v) + " doesn't fit in 8 bits - it is cut to " + cut;
        }
        if (w == 2 && (v < -32768 || v > 65535)) {
            snprintf(cut, sizeof(cut), "0x%04X", (unsigned)(v & 0xFFFF));
            return std::to_string(v) + " doesn't fit in 16 bits - it is cut to " + cut;
        }
    }
    if (p.ok) {
        for (const Operand* o : { &p.a, &p.b })
            if (o->kind == OK::Mem && (o->disp < -32768 || o->disp > 65535))
                return "the address offset " + std::to_string(o->disp) + " doesn't fit in 16 bits";
        if (p.mnem == "INT" && p.a.kind == OK::Imm && (p.a.imm < 0 || p.a.imm > 255))
            return "an interrupt number is 0..255";
        if (p.mnem == "INT" && p.a.kind == OK::Imm && p.a.imm != 0x86 && p.a.imm != 0x87 && p.a.imm != 0x89)
            return "CodeGuru has no DOS or BIOS: only INT 86h and INT 87h exist (and int 0x89, which is INT 87h for the smart check) - a warrior that runs this dies";
        // memory with no size, and nothing else on the line to give it one
        const Operand* mem = (p.a.kind == OK::Mem) ? &p.a : (p.b.kind == OK::Mem ? &p.b : nullptr);
        const std::string& m = p.mnem;
        // a shift's CL is only its count, so it says nothing about the size
        const bool shift = inList(m, kShiftNames);
        const bool sized = (p.a.kind == OK::Reg8 || p.a.kind == OK::Reg16 || p.a.kind == OK::Seg ||
                            (!shift && (p.b.kind == OK::Reg8 || p.b.kind == OK::Reg16 || p.b.kind == OK::Seg)));
        const bool sizeMatters = m == "MOV" || m == "TEST" || inList(m, kAluNames) ||
                                 inList(m, kOneOpNames) || inList(m, kShiftNames);
        if (mem && mem->sizeHint == 0 && !sized && sizeMatters)
            return "the size isn't given, so this works on a BYTE - write " + m +
                   " BYTE [...] or " + m + " WORD [...] to say which";
    }
    if (!bytes.empty()) {
        u8 win[8] = { 0 };
        for (size_t k = 0; k < bytes.size() && k < 8; ++k) win[k] = bytes[k];
        const Insn in = disasm(win, (int)std::min<size_t>(bytes.size(), 8));
        if (in.invalid)
            return "the engine treats this as an invalid opcode - a warrior that reaches it dies";
        if (in.unsupported)
            return "legal 8086, but CodeGuru's engine doesn't support " + std::string(in.mnem[0] ? in.mnem : "it") +
                   " - a warrior that reaches it dies";
    }
    return std::string();
}

} // namespace

// ---------------------------------------------------------------------------
//  Constant expressions -- the value of an EQU, and of a db / dw item
//
//  Numbers in any of the usual spellings, 'A' for a character's code, symbols
//  (labels and EQU names), `$` for the line's own address and `$$` for the
//  start of the code; + - * / %, << >>, & ^ |, unary - + ~ and brackets, with
//  the usual precedence. cond() adds the comparisons and && || ! of %if. A
//  symbol that is not known yet is reported through `unknown` so the caller
//  can try again once more of the file is resolved.
// ---------------------------------------------------------------------------
namespace {

// The characters of a quoted string, or false when `s` is not exactly one.
bool quotedText(const std::string& s, std::string& out) {
    if (s.size() < 2 || (s[0] != '\'' && s[0] != '"' && s[0] != '`')) return false;
    if (s.find(s[0], 1) != s.size() - 1) return false;
    out = s.substr(1, s.size() - 2);
    if (s[0] != '`') return true;
    // `back quotes` know the C escapes
    std::string e;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] != '\\' || i + 1 >= out.size()) { e.push_back(out[i]); continue; }
        const char c = out[++i];
        if (c == 'x') {
            int v = 0, n = 0;
            while (n < 2 && i + 1 < out.size() && isxdigit((unsigned char)out[i + 1])) {
                const char h = (char)toupper((unsigned char)out[++i]);
                v = v * 16 + (h <= '9' ? h - '0' : h - 'A' + 10); ++n;
            }
            e.push_back((char)v);
        }
        else e.push_back(c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c == '0' ? '\0' :
                         c == 'a' ? '\a' : c == 'b' ? '\b' : c == 'e' ? '\x1b' : c);
    }
    out.swap(e);
    return true;
}

struct ExprEval {
    const std::string& s;
    const std::map<std::string, int>& syms;
    long long here, start;
    size_t i = 0;
    bool bad = false;
    std::string unknown;

    ExprEval(const std::string& text, const std::map<std::string, int>& m, long long at, long long from = 0)
        : s(text), syms(m), here(at), start(from) {}

    void ws() { while (i < s.size() && isspace((unsigned char)s[i])) ++i; }
    bool eat(const char* op) {
        ws();
        const size_t n = strlen(op);
        if (s.compare(i, n, op) != 0) return false;
        i += n;
        return true;
    }

    long long primary() {
        ws();
        if (i >= s.size()) { bad = true; return 0; }
        const unsigned char c = (unsigned char)s[i];
        if (c == '(') {
            ++i;
            const long long v = conds ? cond() : bitOr();
            ws();
            if (i < s.size() && s[i] == ')') ++i; else bad = true;
            return v;
        }
        if (c == '\'' || c == '"' || c == '`') {
            const size_t e = s.find((char)c, i + 1);
            std::string t;
            if (e == std::string::npos || !quotedText(s.substr(i, e - i + 1), t) || t.empty() || t.size() > 8) {
                bad = true;
                return 0;
            }
            i = e + 1;
            unsigned long long v = 0;                        // 'AB' is 4241h: the first one lowest
            for (size_t k = t.size(); k-- > 0; ) v = (v << 8) | (unsigned char)t[k];
            return (long long)v;
        }
        if (c == '$' && !(i + 1 < s.size() && isdigit((unsigned char)s[i + 1]))) {
            ++i;
            if (i < s.size() && s[i] == '$') { ++i; return start; }
            return here;
        }
        if (isdigit(c) || c == '$') {
            size_t j = i + 1;
            while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_')) ++j;
            long long v;
            if (!parseNumber(s.substr(i, j - i), v)) bad = true;
            i = j;
            return bad ? 0 : v;
        }
        if (isalpha(c) || c == '_' || c == '.') {
            size_t j = i;
            while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '.')) ++j;
            const std::string tok = s.substr(i, j - i);
            i = j;
            auto it = syms.find(upper(tok));
            if (it != syms.end()) return it->second;
            if (unknown.empty()) unknown = tok;
            return 0;
        }
        bad = true;
        return 0;
    }
    int depth = 0;
    long long unary() {
        ws();
        if (depth > 200) { bad = true; return 0; }
        struct Deeper { int& d; Deeper(int& x) : d(x) { ++d; } ~Deeper() { --d; } } deeper(depth);
        if (i < s.size() && s[i] == '-') { ++i; return (long long)(0ull - (unsigned long long)unary()); }
        if (i < s.size() && s[i] == '+') { ++i; return unary(); }
        if (i < s.size() && s[i] == '~') { ++i; return ~unary(); }
        if (conds && i < s.size() && s[i] == '!' && s.compare(i, 2, "!=") != 0) { ++i; return !unary(); }
        return primary();
    }
    long long product() {
        long long v = unary();
        for (;;) {
            ws();
            if (i >= s.size() || (s[i] != '*' && s[i] != '/' && s[i] != '%')) return v;
            const char op = s[i++];
            if (op != '*' && i < s.size() && s[i] == op) ++i;    // NASM's signed // and %%
            const long long r = unary();
            if (op == '*') v = (long long)((unsigned long long)v * (unsigned long long)r);
            else if (r == 0) { bad = true; return 0; }       // dividing by zero
            else if (r == -1) v = (op == '/') ? (long long)(0ull - (unsigned long long)v) : 0;
            else v = (op == '/') ? v / r : v % r;
        }
    }
    long long sum() {
        long long v = product();
        for (;;) {
            ws();
            if (i >= s.size() || (s[i] != '+' && s[i] != '-')) return v;
            const char op = s[i++];
            const unsigned long long r = (unsigned long long)product();
            v = (long long)((op == '+') ? (unsigned long long)v + r : (unsigned long long)v - r);
        }
    }
    long long shift() {
        long long v = sum();
        for (;;) {
            const bool left = eat("<<");
            if (!left && !eat(">>")) return v;
            const long long n = sum();
            if (n < 0 || n > 63) v = 0;
            else v = left ? (long long)((unsigned long long)v << n) : (long long)((unsigned long long)v >> n);
        }
    }
    long long bitAnd() {
        long long v = shift();
        for (;;) {
            ws();
            if (i >= s.size() || s[i] != '&' || s.compare(i, 2, "&&") == 0) return v;
            ++i;
            v &= shift();
        }
    }
    long long bitXor() {
        long long v = bitAnd();
        while (ws(), i < s.size() && s[i] == '^') { ++i; v ^= bitAnd(); }
        return v;
    }
    long long bitOr() {
        long long v = bitXor();
        for (;;) {
            ws();
            if (i >= s.size() || s[i] != '|' || s.compare(i, 2, "||") == 0) return v;
            ++i;
            v |= bitXor();
        }
    }
    long long compare() {
        const long long v = bitOr();
        if (eat("==")) return v == bitOr();
        if (eat("!=") || eat("<>")) return v != bitOr();
        if (eat("<=")) return v <= bitOr();
        if (eat(">=")) return v >= bitOr();
        if (eat("<")) return v < bitOr();
        if (eat(">")) return v > bitOr();
        if (eat("=")) return v == bitOr();
        return v;
    }
    long long both() {
        long long v = compare();
        while (eat("&&")) { const long long r = compare(); v = v && r; }
        return v;
    }
    bool conds = false;
    long long cond() {
        long long v = both();
        while (eat("||")) { const long long r = both(); v = v || r; }
        return v;
    }
    // The whole text as one expression; false if it is not one.
    bool run(long long& out, bool withConds = false) {
        conds = withConds;
        out = withConds ? cond() : bitOr();
        ws();
        if (i != s.size()) bad = true;
        return !bad && unknown.empty();
    }
};

bool constExpr(const std::string& text, long long& v) {
    static const std::map<std::string, int> none;
    if (text.find('$') != std::string::npos) return false;
    ExprEval ev(text, none, 0);
    return ev.run(v);
}

// Whether an EQU's value is an alias for text -- a register, a memory operand,
// a size keyword -- rather than a number. Those are substituted the way
// %define is; everything else is a constant.
bool equIsText(const std::string& v) {
    if (v.find_first_of("[],:'\"") != std::string::npos) return true;
    size_t i = 0;
    while (i < v.size()) {
        const unsigned char c = (unsigned char)v[i];
        if (isdigit(c)) { while (i < v.size() && isalnum((unsigned char)v[i])) ++i; continue; }
        if (!isalpha(c) && c != '_' && c != '.') { ++i; continue; }
        size_t j = i;
        while (j < v.size() && (isalnum((unsigned char)v[j]) || v[j] == '_' || v[j] == '.')) ++j;
        const std::string u = upper(v.substr(i, j - i));
        if (regIndex(R8, 8, u) >= 0 || regIndex(R16, 8, u) >= 0 || regIndex(SEG4, 4, u) >= 0 ||
            u == "BYTE" || u == "WORD" || u == "PTR" || u == "FAR" || u == "SHORT" || u == "NEAR")
            return true;
        // an instruction ("x equ nop"): a known mnemonic encodes to something
        if (i == 0 && !encodeVariants(v, 0).empty()) return true;
        i = j;
    }
    return false;
}
} // namespace

// ---------------------------------------------------------------------------
//  assemble
// ---------------------------------------------------------------------------
AsmResult assemble(const std::string& src, const AsmOptions& opt) {
    AsmResult res;
    res.ok = true;
    auto fail = [&res](int line, const std::string& why) {
        res.diags.push_back({ line, true, why });
        res.ok = false;
    };

    // ---- split into lines, peel labels / comments -------------------------
    struct Row {
        int line = 0;
        std::string label;
        std::string body;         // instruction text, may be empty
        std::vector<std::string> dbItems;   // db / dw / dd / dq: one expression or string per item
        int  unit = 1;            // bytes per item
        bool isDb = false;
        bool isAlign = false;     // align N: fills with alignFill up to a multiple of `times`
        int  alignFill = 0x90;
        std::string times;        // TIMES count (also RESB's, and ALIGN's N); empty = once
        int  reps = 1;            // what that came to
        bool repsOk = true;
        int  altIndex = -1;       // ;$N  -> pick encoding N of `body`
        int  offset = 0, length = 0;
        // NAME EQU expr: a constant symbol. It takes no room; its value is
        // worked out with the labels, so it may use them, other EQUs and $.
        std::string equName, equExpr;
        bool equDone = false;     // resolved in the current sizing pass
    };
    std::vector<Row> rows;

    // The preprocessor, NASM's: single-line macros (%define, textual,
    // forward-only -- a line only sees the ones above it -- and
    // case-insensitive like everything else here), %assign, %macro, %rep and
    // the %if family. Lines wait in `feed`; a macro or a %rep puts its own
    // lines at the front of it.
    std::map<std::string, std::string> defines;
    std::map<std::string, FnDefine> fnDefines;
    struct Feed { std::string text; int line; int mark; };   // mark >= 0: the end of a %rep, and its %if depth
    struct Macro { int lo = 0, hi = 0; bool greedy = false; std::vector<std::string> defaults; std::vector<Feed> body; };
    std::map<std::string, std::vector<Macro>> macros;
    struct Cond { bool active, taken, parent; int line; };
    std::vector<Cond> conds;
    std::map<std::string, int> early;      // EQUs already worth a number, for %if / %rep / %assign
    std::string scope;                     // the last ordinary label: ".x" after "main:" is "main.x"
    bool orgSet = false;
    int  base = opt.org;                   // the address of the first byte
    int  expansions = 0;

    auto expand = [&](const std::string& s) { return expandDefines(s, defines, fnDefines); };
    // A number needed right now, before any label has an address.
    auto evalNow = [&](const std::string& text, long long& v, std::string& why, bool cond) {
        const std::string t = trim(expand(text));
        ExprEval ev(t, early, 0);
        if (ev.run(v, cond)) return true;
        why = !ev.unknown.empty() ? ev.unknown + " has no value yet at this point" : "can't work out: " + (t.empty() ? "(nothing)" : t);
        return false;
    };
    // ";" starts a comment, but not inside quotes.
    auto commentAt = [](const std::string& s) {
        char q = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (q) { if (s[i] == q) q = 0; continue; }
            if (s[i] == ';') return i;
            if ((s[i] == '\'' || s[i] == '"' || s[i] == '`') && s.find(s[i], i + 1) != std::string::npos) q = s[i];
        }
        return std::string::npos;
    };
    auto wordEnd = [](const std::string& s, size_t from) {
        while (from < s.size() && !isspace((unsigned char)s[from])) ++from;
        return from;
    };
    // The size of one item of a data directive, or 0 when `m` is not one.
    auto dataUnit = [](const std::string& m) {
        return m == "DB" ? 1 : m == "DW" ? 2 : m == "DD" ? 4 : m == "DQ" ? 8 : 0;
    };
    auto resUnit = [](const std::string& m) {
        return m == "RESB" ? 1 : m == "RESW" ? 2 : m == "RESD" ? 4 : m == "RESQ" ? 8 : 0;
    };
    auto startsStatement = [&](const std::string& m) { return dataUnit(m) || resUnit(m) || knownMnemonic(m); };
    // ".x" belongs to the ordinary label above it.
    auto qualify = [&](const std::string& s) {
        if (scope.empty() || s.find('.') == std::string::npos) return s;
        std::string out;
        char q = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (q) { if (c == q) q = 0; out.push_back(c); continue; }
            if (c == '\'' || c == '"' || c == '`') q = c;
            const char p = i ? s[i - 1] : ' ', n = i + 1 < s.size() ? s[i + 1] : ' ';
            if (c == '.' && !isalnum((unsigned char)p) && p != '_' && p != '.' && (isalpha((unsigned char)n) || n == '_'))
                out += scope;
            out.push_back(c);
        }
        return out;
    };
    // 'A' in an instruction is the number 65.
    auto charsToNumbers = [](const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size(); ) {
            const char c = s[i];
            const size_t e = (c == '\'' || c == '"' || c == '`') ? s.find(c, i + 1) : std::string::npos;
            long long v;
            if (e != std::string::npos && constExpr(s.substr(i, e - i + 1), v)) { out += std::to_string(v); i = e + 1; }
            else { out.push_back(c); ++i; }
        }
        return out;
    };
    // The items of a data line, with MASM's `N dup (a, b)` written out.
    std::function<bool(const std::vector<std::string>&, std::vector<std::string>&, std::string&)> dataItems =
        [&](const std::vector<std::string>& in, std::vector<std::string>& out, std::string& why) {
        for (const std::string& item : in) {
            if (item == "?") { out.push_back("0"); continue; }
            const std::string u = upper(item);
            size_t d = std::string::npos;
            if (item[0] != '\'' && item[0] != '"' && item[0] != '`')
                for (size_t p = u.find("DUP"); p != std::string::npos; p = u.find("DUP", p + 1))
                    if (p > 0 && (isspace((unsigned char)u[p - 1]) || u[p - 1] == ')') &&
                        (p + 3 == u.size() || isspace((unsigned char)u[p + 3]) || u[p + 3] == '(')) { d = p; break; }
            if (d == std::string::npos) { out.push_back(item); continue; }
            long long n;
            if (!evalNow(item.substr(0, d), n, why, false)) return false;
            std::string inner = trim(item.substr(d + 3));
            if (inner.size() < 2 || inner[0] != '(' || inner.back() != ')') { why = "DUP needs its values in brackets: 4 dup (0)"; return false; }
            std::vector<std::string> one;
            if (!dataItems(splitOps(inner.substr(1, inner.size() - 2)), one, why)) return false;
            if (n < 0 || (long long)out.size() + n * (long long)one.size() > 65536) { why = "DUP count out of range: " + std::to_string(n); return false; }
            for (long long k = 0; k < n; ++k) out.insert(out.end(), one.begin(), one.end());
        }
        return true;
    };

    std::deque<Feed> feed;
    {
        size_t pos = 0;
        int lineNo = 0;
        while (pos <= src.size()) {
            const size_t nl = src.find('\n', pos);
            feed.push_back({ src.substr(pos, (nl == std::string::npos ? src.size() : nl) - pos), lineNo++, -1 });
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }

    // a %macro or %rep whose body is being read
    struct Collect { bool on = false, rep = false; int line = 0, nest = 0; long long count = 0; std::string name; Macro m; } col;

    while (!feed.empty()) {
        const Feed fl = feed.front();
        feed.pop_front();
        if (fl.mark >= 0) continue;
        if (rows.size() > 60000) { fail(fl.line, "the macros here never stop producing lines"); break; }

        std::string line = fl.text;
        Row r;
        r.line = fl.line;

        // a ";$" comment names the instruction a db line really encodes
        const size_t alt = line.find(";$");
        std::string altText;
        if (alt != std::string::npos) {
            std::string a = trim(line.substr(alt + 2));
            r.altIndex = 0;
            size_t k = 0;
            while (k < a.size() && isdigit((unsigned char)a[k])) k++;
            if (k > 0) { r.altIndex = atoi(a.substr(0, k).c_str()); a = trim(a.substr(k)); }
            if (r.altIndex < 0) r.altIndex = 0;
            altText = a;
            line = line.substr(0, alt);
        } else {
            const size_t c = commentAt(line);
            if (c != std::string::npos) line = line.substr(0, c);
        }

        std::string t = trim(line);
        const std::string dir = (!t.empty() && t[0] == '%') ? upper(t.substr(0, wordEnd(t, 0))) : std::string();
        const std::string rest = dir.empty() ? std::string() : trim(t.substr(wordEnd(t, 0)));
        const bool isMacroDir = (dir == "%MACRO" || dir == "%IMACRO");

        // ---- the body of a %macro / %rep, up to its own end ----------------
        if (col.on) {
            const bool opens = col.rep ? dir == "%REP" : isMacroDir;
            const bool closes = col.rep ? dir == "%ENDREP" : (dir == "%ENDMACRO" || dir == "%ENDM");
            if (opens) col.nest++;
            if (closes && col.nest-- == 0) {
                col.on = false;
                if (!col.rep) macros[col.name].push_back(col.m);
                else if ((long long)col.m.body.size() * col.count > 60000) fail(col.line, "%rep repeats too many lines");
                else {
                    std::vector<Feed> all;
                    for (long long k = 0; k < col.count; ++k)
                        for (Feed b : col.m.body) {
                            if (k) b.line = col.line;       // the repeats belong to the %rep line
                            all.push_back(b);
                        }
                    all.push_back({ std::string(), col.line, (int)conds.size() });
                    feed.insert(feed.begin(), all.begin(), all.end());
                }
            }
            else col.m.body.push_back(fl);
            rows.push_back(r);
            continue;
        }

        // ---- %if and friends, seen even while skipping ----------------------
        if (!dir.empty()) {
            const bool on = conds.empty() || conds.back().active;
            const bool isElif = dir.rfind("%ELIF", 0) == 0 || dir.rfind("%ELSEIF", 0) == 0;
            if (dir.rfind("%IF", 0) == 0 || isElif) {
                const std::string kind = dir.substr(isElif ? (dir[3] == 'S' ? 7 : 5) : 3);
                if (isElif && conds.empty()) { fail(r.line, dir + " without a %if above it"); rows.push_back(r); continue; }
                const bool look = isElif ? (conds.back().parent && !conds.back().taken) : on;
                bool yes = false;
                if (look) {
                    if (kind == "DEF" || kind == "NDEF") {
                        const std::string n = upper(rest);
                        yes = (defines.count(n) || fnDefines.count(n)) == (kind == "DEF");
                    } else if (kind == "MACRO" || kind == "NMACRO") {
                        yes = (macros.count(upper(rest.substr(0, wordEnd(rest, 0)))) != 0) == (kind == "MACRO");
                    } else if (kind == "IDN" || kind == "IDNI" || kind == "NIDN" || kind == "NIDNI") {
                        const std::vector<std::string> ab = splitOps(expand(rest));
                        const bool any = kind.back() == 'I';
                        const std::string a = ab.size() > 0 ? ab[0] : "", b = ab.size() > 1 ? ab[1] : "";
                        yes = (any ? upper(a) == upper(b) : a == b) == (kind[0] == 'I');
                    } else if (kind == "EMPTY" || kind == "NEMPTY") {
                        yes = trim(expand(rest)).empty() == (kind == "EMPTY");
                    } else if (kind.empty() || kind == "N") {
                        long long v = 0;
                        std::string why;
                        if (!evalNow(rest, v, why, true)) fail(r.line, dir + ": " + why);
                        else yes = (v != 0) == kind.empty();
                    } else fail(r.line, "unknown directive: " + t.substr(0, wordEnd(t, 0)));
                }
                if (isElif) { conds.back().active = yes; if (yes) conds.back().taken = true; }
                else conds.push_back({ yes, yes, on, r.line });
                rows.push_back(r);
                continue;
            }
            if (dir == "%ELSE" || dir == "%ENDIF") {
                if (conds.empty()) fail(r.line, dir + " without a %if above it");
                else if (dir == "%ENDIF") conds.pop_back();
                else { Cond& c = conds.back(); c.active = c.parent && !c.taken; c.taken = true; }
                rows.push_back(r);
                continue;
            }
        }
        if (!conds.empty() && !conds.back().active) { rows.push_back(r); continue; }

        // ---- the other % directives ------------------------------------------
        if (!dir.empty()) {
            if (dir == "%DEFINE" || dir == "%DEF" || dir == "%IDEFINE" || dir == "%XDEFINE" || dir == "%IXDEFINE" ||
                dir == "%ASSIGN" || dir == "%IASSIGN") {
                size_t ne = 0;
                while (ne < rest.size() && !isspace((unsigned char)rest[ne]) && rest[ne] != '(') ++ne;
                const std::string name = rest.substr(0, ne);
                std::string value = ne < rest.size() ? rest.substr(ne) : std::string();
                std::string low = dir;
                for (char& c : low) c = (char)tolower((unsigned char)c);
                if (!isIdent(name))
                    fail(r.line, low + " needs a name: " + low + " NAME value");
                else if (dir == "%ASSIGN" || dir == "%IASSIGN") {
                    long long v;
                    std::string why;
                    if (!evalNow(value, v, why, false)) fail(r.line, "%assign " + name + ": " + why);
                    else defines[upper(name)] = std::to_string(v);
                }
                else if (!value.empty() && value[0] == '(') {
                    const size_t close = value.find(')');
                    if (close == std::string::npos) fail(r.line, low + " " + name + ": missing )");
                    else {
                        FnDefine fd;
                        for (const std::string& p : splitOps(value.substr(1, close - 1))) fd.params.push_back(upper(p));
                        fd.body = trim(value.substr(close + 1));
                        fnDefines[upper(name)] = fd;
                    }
                }
                else defines[upper(name)] = trim(dir.find('X') != std::string::npos ? expand(value) : value);
            }
            else if (dir == "%UNDEF") { defines.erase(upper(rest)); fnDefines.erase(upper(rest)); }
            else if (isMacroDir) {
                // %macro NAME 2   /   1-3 default, default   /   1+
                const size_t ne = wordEnd(rest, 0);
                const std::string name = rest.substr(0, ne);
                std::string spec = ne < rest.size() ? trim(rest.substr(ne)) : std::string();
                col = Collect();
                col.on = true;
                col.line = r.line;
                col.name = upper(name);
                const size_t se = wordEnd(spec, 0);
                std::string cnt = spec.substr(0, se);
                if (se < spec.size()) col.m.defaults = splitOps(trim(spec.substr(se)));
                if (!cnt.empty() && cnt.back() == '+') { col.m.greedy = true; cnt.pop_back(); }
                const size_t dash = cnt.find('-');
                long long lo = 0, hi = 0;
                bool good = isIdent(name) && parseNumber(cnt.substr(0, dash), lo);
                hi = lo;
                if (dash != std::string::npos) {
                    if (cnt.substr(dash + 1) == "*") hi = 1000;
                    else good = good && parseNumber(cnt.substr(dash + 1), hi);
                }
                if (!good) fail(r.line, "%macro needs a name and how many parameters it takes: %macro NAME 2");
                col.m.lo = (int)lo;
                col.m.hi = (int)hi;
            }
            else if (dir == "%REP") {
                col = Collect();
                col.on = col.rep = true;
                col.line = r.line;
                std::string why;
                if (!evalNow(rest, col.count, why, false)) { fail(r.line, "%rep: " + why); col.count = 0; }
                if (col.count < 0) col.count = 0;
                if (col.count > 65536) { fail(r.line, "%rep count out of range"); col.count = 0; }
            }
            else if (dir == "%EXITREP") {
                bool inRep = false;
                for (const Feed& x : feed) if (x.mark >= 0) inRep = true;
                if (!inRep) fail(r.line, "%exitrep outside a %rep");
                while (inRep && !feed.empty()) {
                    const int mark = feed.front().mark;
                    feed.pop_front();
                    if (mark >= 0) { conds.resize(std::min(conds.size(), (size_t)mark)); break; }
                }
            }
            else if (dir == "%ERROR" || dir == "%FATAL") fail(r.line, rest.empty() ? dir : rest);
            else if (dir == "%WARNING") { res.diags.push_back({ r.line, false, rest }); res.hasWarning = true; }
            else if (dir == "%ENDREP" || dir == "%ENDMACRO" || dir == "%ENDM")
                fail(r.line, dir + std::string(" without a ") + (dir == "%ENDREP" ? "%rep" : "%macro") + " above it");
            else if (dir == "%INCLUDE")
                fail(r.line, "%include isn't supported - a survivor is one file, so paste the other one in");
            else fail(r.line, "unknown directive: " + t.substr(0, wordEnd(t, 0)));
            rows.push_back(r);
            continue;
        }

        // [bits 16], [org 100h]: the same directives, in brackets
        if (t.size() > 2 && t[0] == '[' && t.back() == ']') {
            const std::string in = trim(t.substr(1, t.size() - 2));
            const std::string w = upper(in.substr(0, wordEnd(in, 0)));
            if (w == "BITS" || w == "ORG" || w == "CPU" || w == "SECTION" || w == "SEGMENT" || w == "GLOBAL") t = in;
        }

        // NAME EQU value  (also "NAME: EQU value"). A number or an
        // expression becomes a constant symbol; a register, a memory
        // operand or an instruction is an alias, substituted like %define.
        {
            size_t j = 0;
            while (j < t.size() && (isalnum((unsigned char)t[j]) || t[j] == '_' || t[j] == '.')) ++j;
            size_t k = j;
            while (k < t.size() && (t[k] == ' ' || t[k] == '\t')) ++k;
            if (k < t.size() && t[k] == ':') { ++k; while (k < t.size() && (t[k] == ' ' || t[k] == '\t')) ++k; }
            size_t e = k;
            while (e < t.size() && isalpha((unsigned char)t[e])) ++e;
            const bool equ = j > 0 && upper(t.substr(k, e - k)) == "EQU" &&
                             (e == t.size() || t[e] == ' ' || t[e] == '\t');
            if (equ) {
                const std::string name = upper(qualify(t.substr(0, j)));
                const std::string value = trim(qualify(expand(trim(t.substr(e)))));
                std::string str;
                if (!isIdent(name) || regIndex(R8, 8, name) >= 0 || regIndex(R16, 8, name) >= 0 ||
                    regIndex(SEG4, 4, name) >= 0) {
                    fail(r.line, "EQU needs a name of its own: NAME equ value");
                } else if (value.empty()) {
                    fail(r.line, "EQU needs a value: " + name + " equ value");
                } else if (equIsText(value)) {
                    defines[name] = value;          // an alias, from here on
                } else {
                    r.equName = name;
                    r.equExpr = value;
                    long long v;
                    ExprEval ev(r.equExpr, early, 0);
                    if (value.find('$') == std::string::npos && ev.run(v)) early[name] = (int)v;
                }
                rows.push_back(r);
                continue;
            }
        }

        // label:  -- but ES: / CS: / SS: / DS: are segment-override prefixes
        auto setLabel = [&](const std::string& name) {
            r.label = upper(name[0] == '.' ? qualify(name) : name);
            if (name[0] != '.') scope = upper(name);
        };
        const size_t colon = t.find(':');
        if (colon != std::string::npos) {
            std::string lab = trim(t.substr(0, colon));
            const std::string labU = upper(lab);
            const bool isSegPrefix = trim(t.substr(colon + 1)).empty() &&
                                     regIndex(SEG4, 4, labU) >= 0;
            if (!lab.empty() && !isSegPrefix &&
                lab.find_first_of(" \t[]'\"`") == std::string::npos) {
                setLabel(lab);
                t = trim(t.substr(colon + 1));
            }
        }
        if (!altText.empty()) {
            // The ";$" note IS the instruction: editing it re-derives the db
            // bytes in front of it, rather than the other way round.
            t = altText;
        }

        // ---- a %macro by name: its lines, with the arguments put in ----------
        {
            const size_t we = wordEnd(t, 0);
            auto mi = macros.find(upper(t.substr(0, we)));
            if (mi != macros.end()) {
                const std::string argText = trim(t.substr(we));
                std::vector<std::string> args = splitOps(argText);
                const Macro* m = nullptr;
                for (const Macro& c : mi->second)
                    if ((int)args.size() >= c.lo && ((int)args.size() <= c.hi || c.greedy)) m = &c;
                rows.push_back(r);                       // the label in front, if any
                if (!m) {
                    fail(r.line, "macro " + t.substr(0, we) + " doesn't take " + std::to_string(args.size()) + " parameter(s)");
                    continue;
                }
                if (++expansions > 4000) { fail(r.line, "macro " + t.substr(0, we) + " keeps calling itself"); break; }
                if (m->greedy && (int)args.size() > m->hi && m->hi > 0) {
                    // the last parameter takes everything that is left
                    std::string tail;
                    for (size_t k = (size_t)m->hi - 1; k < args.size(); ++k) tail += (tail.empty() ? "" : ", ") + args[k];
                    args.resize((size_t)m->hi - 1);
                    args.push_back(tail);
                }
                for (size_t k = args.size(); k < (size_t)m->hi && k - (size_t)m->lo < m->defaults.size(); ++k)
                    args.push_back(m->defaults[k - (size_t)m->lo]);
                for (std::string& a : args) if (a.size() >= 2 && a[0] == '{' && a.back() == '}') a = a.substr(1, a.size() - 2);
                const std::string own = "..@" + std::to_string(expansions) + ".";
                std::vector<Feed> out;
                for (const Feed& b : m->body) {
                    std::string s;
                    for (size_t k = 0; k < b.text.size(); ) {
                        if (b.text[k] != '%' || k + 1 >= b.text.size()) { s.push_back(b.text[k++]); continue; }
                        const char n = b.text[k + 1];
                        if (n == '%') { s += own; k += 2; continue; }        // %%label: this use's own
                        size_t d = k + 1;
                        const bool brace = n == '{';
                        if (brace) ++d;
                        size_t e = d;
                        while (e < b.text.size() && isdigit((unsigned char)b.text[e])) ++e;
                        if (e == d || (brace && (e >= b.text.size() || b.text[e] != '}'))) { s.push_back(b.text[k++]); continue; }
                        const int idx = atoi(b.text.substr(d, e - d).c_str());
                        if (idx == 0) s += std::to_string(args.size());
                        else if (idx <= (int)args.size()) s += args[(size_t)idx - 1];
                        k = e + (brace ? 1 : 0);
                    }
                    out.push_back({ s, r.line, b.mark });
                }
                feed.insert(feed.begin(), out.begin(), out.end());
                continue;
            }
        }

        t = trim(expand(t));
        std::string m = upper(t.substr(0, wordEnd(t, 0)));

        // "buffer db 0", "main proc": a name in front without its colon
        {
            const std::string after = trim(t.substr(std::min(t.size(), m.size())));
            const std::string m2 = upper(after.substr(0, wordEnd(after, 0)));
            if (!after.empty() && isIdent(m) && !startsStatement(m) && m != "TIMES" && r.label.empty() &&
                (dataUnit(m2) || resUnit(m2) || m2 == "TIMES" || m2 == "PROC" || m2 == "ENDP" || m2 == "ENDS" || m2 == "SEGMENT")) {
                if (m2 != "ENDP" && m2 != "ENDS" && m2 != "SEGMENT") setLabel(t.substr(0, m.size()));
                t = (dataUnit(m2) || resUnit(m2) || m2 == "TIMES") ? after : std::string();
                m = t.empty() ? std::string() : m2;
            }
        }

        // ---- directives about the file rather than the code ------------------
        if (m == "BITS" || m == "USE32" || m == "USE64") {
            const std::string n = trim(t.substr(m.size()));
            if (m != "BITS" || n != "16") fail(r.line, "CodeGuru's survivors are 16-bit code: only BITS 16");
            t.clear();
        }
        else if (m == "ORG") {
            long long v;
            std::string why;
            if (!evalNow(t.substr(3), v, why, false)) fail(r.line, "ORG: " + why);
            else if (v < 0 || v > 0xFFFF) fail(r.line, "ORG is an address from 0 to 0FFFFh");
            else if (orgSet && base != (int)v) fail(r.line, "ORG is already set");
            else { base = (int)v; orgSet = true; }
            t.clear();
        }
        else if (m == "USE16" || m == "CPU" || m == "SECTION" || m == "SEGMENT" || m == "GLOBAL" || m == "PUBLIC" ||
                 m == "ASSUME" || m == "END" || m == "ENDS" || m == "ENDP" || m == ".MODEL" || m == ".CODE" ||
                 m == ".DATA" || m == ".STACK" || m == ".8086")
            t.clear();                               // nothing to do for a bare block of code
        if (t.empty()) { rows.push_back(r); continue; }

        t = qualify(t);

        // ---- TIMES n statement -------------------------------------------------
        if (m == "TIMES") {
            const std::string s = trim(t.substr(5));
            size_t at = std::string::npos;
            char q = 0;
            for (size_t i = 0; i < s.size() && at == std::string::npos; ) {
                const char c = s[i];
                if (q) { if (c == q) q = 0; ++i; continue; }
                if (c == '\'' || c == '"' || c == '`') { q = c; ++i; continue; }
                if (!isalnum((unsigned char)c) && c != '_' && c != '.' && c != '$') { ++i; continue; }
                size_t e = i;
                while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_' || s[e] == '.' || s[e] == '$')) ++e;
                if (i > 0 && startsStatement(upper(s.substr(i, e - i)))) at = i;
                i = e;
            }
            if (at == std::string::npos) {
                fail(r.line, "TIMES needs a count and what to repeat: times 4 db 0");
                rows.push_back(r);
                continue;
            }
            r.times = trim(s.substr(0, at));
            t = trim(s.substr(at));
            m = upper(t.substr(0, wordEnd(t, 0)));
        }

        // ---- data ---------------------------------------------------------------
        if (const int unit = dataUnit(m)) {
            std::string why;
            r.isDb = true;
            r.unit = unit;
            if (!dataItems(splitOps(trim(t.substr(2))), r.dbItems, why)) fail(r.line, why);
        }
        else if (const int runit = resUnit(m)) {
            // room for n items: on its own or repeated, it is n (times) zeros
            const std::string n = trim(t.substr(4));
            r.isDb = true;
            r.unit = runit;
            r.dbItems.push_back("0");
            if (n.empty()) fail(r.line, m + " needs a count: " + m + " 4");
            r.times = r.times.empty() ? n : "(" + r.times + ")*(" + n + ")";
        }
        else if (m == "ALIGN" || m == "ALIGNB") {
            const std::vector<std::string> a = splitOps(trim(t.substr(m.size())));
            r.isAlign = true;
            r.times = a.empty() ? std::string() : a[0];
            r.alignFill = (m == "ALIGNB") ? 0 : 0x90;
            if (a.empty()) { fail(r.line, "ALIGN needs a number: align 16"); r.isAlign = false; }
            if (a.size() > 1) {
                const std::string f = trim(a[1]);
                const std::string fu = upper(f.substr(0, wordEnd(f, 0)));
                const std::string fv = fu == "DB" ? trim(f.substr(2)) : fu == "RESB" ? std::string("0") : fu == "NOP" ? std::string("0x90") : f;
                long long v;
                std::string why;
                if (evalNow(fv, v, why, false)) r.alignFill = (int)(v & 0xFF);
                else fail(r.line, "ALIGN can fill with one byte only: align 16, db 0");
            }
        }
        else r.body = charsToNumbers(t);
        rows.push_back(r);
    }
    if (col.on) fail(col.line, col.rep ? "%rep without its %endrep" : "%macro without its %endmacro");
    for (const Cond& c : conds) fail(c.line, "%if without its %endif");

    // a name defined twice is an error, whichever way it was defined
    {
        std::map<std::string, int> seen;
        for (const Row& r : rows) {
            const std::string& n = !r.equName.empty() ? r.equName : r.label;
            if (n.empty()) continue;
            auto it = seen.find(n);
            if (it != seen.end())
                fail(r.line, n + " is already defined on line " + std::to_string(it->second + 1));
            else seen[n] = r.line;
        }
    }

    // ---- sizing: iterate to a fixed point ---------------------------------
    // A branch is short or near depending on how far its target turns out to
    // be, and that distance depends on every branch size before it. Start with
    // the shortest guess and re-run until nothing moves.
    std::map<std::string, int> labels;

    // ".x" written under another label than the one it belongs to: still found
    // when there is only one ".x" in the file.
    std::map<std::string, std::string> onlyLocal;
    for (const Row& r : rows) {
        const size_t dot = r.label.rfind('.');
        if (dot == std::string::npos) continue;
        auto ins = onlyLocal.emplace(r.label.substr(dot), r.label);
        if (!ins.second) ins.first->second.clear();
    }
    auto findLabel = [&](const std::string& U) {
        auto it = labels.find(U);
        const size_t dot = U.rfind('.');
        if (it != labels.end() || dot == std::string::npos) return it;
        auto lo = onlyLocal.find(U.substr(dot));
        return (lo == onlyLocal.end() || lo->second.empty()) ? it : labels.find(lo->second);
    };

    // Words that look like identifiers but are part of the syntax, so they are
    // never label references.
    auto isReserved = [](const std::string& u) {
        if (regIndex(R8, 8, u) >= 0 || regIndex(R16, 8, u) >= 0 || regIndex(SEG4, 4, u) >= 0)
            return true;
        return u == "BYTE" || u == "WORD" || u == "PTR" || u == "FAR" ||
               u == "SHORT" || u == "NEAR";
    };

    // Substitute every declared label wherever it appears in the operands: a
    // branch target, a plain immediate ("add ax, zombie") or a displacement
    // inside brackets ("[bx + thecopy]"). Branch encodings turn the absolute
    // address back into a displacement themselves, so one rule covers both.
    auto bodyWithLabels = [&](const Row& r, bool haveLabels, std::string* unknown) {
        const std::string& text = r.body;
        const size_t sp = mnemEnd(text);
        if (sp == std::string::npos) return text;

        std::string out = text.substr(0, sp);
        const std::string ops = text.substr(sp);
        size_t i = 0;
        while (i < ops.size()) {
            const unsigned char c0 = (unsigned char)ops[i];
            // "$" is this instruction's own address, as every assembler spells
            // it, "$$" the start of the code -- and "$0FF" a hex number
            const bool hexNum = c0 == '$' && i + 1 < ops.size() && isdigit((unsigned char)ops[i + 1]);
            if (c0 == '$' && !hexNum) {
                const bool start = i + 1 < ops.size() && ops[i + 1] == '$';
                out += std::to_string(start ? base : r.offset);
                i += start ? 2 : 1;
                continue;
            }
            if (isdigit(c0) || hexNum) {
                // a number is one token however it is spelled: "100h" must not
                // read as 100 followed by a symbol called h
                size_t j = i + 1;
                while (j < ops.size() && (isalnum((unsigned char)ops[j]) || ops[j] == '_')) ++j;
                out += ops.substr(i, j - i);
                i = j;
                continue;
            }
            if (!isalpha(c0) && c0 != '_' && c0 != '.') { out.push_back(ops[i++]); continue; }

            size_t j = i;
            while (j < ops.size()) {
                const unsigned char c = (unsigned char)ops[j];
                if (!isalnum(c) && c != '_' && c != '.' && c != '@') break;
                ++j;
            }
            const std::string tok = ops.substr(i, j - i);
            const std::string U = upper(tok);
            long long dummy;

            auto it = findLabel(U);
            if (U == "OFFSET" && it == labels.end()) { }         // MASM's "offset label" is the label
            else if (isReserved(U))      out += tok;             // syntax
            else if (it != labels.end()) out += std::to_string(it->second);
            else if (parseNumber(tok, dummy)) out += tok;        // a number like FFh
            else if (!haveLabels)        out += std::to_string(r.offset);
            else { out += tok; if (unknown && unknown->empty()) *unknown = tok; }
            i = j;
        }

        // An operand that is a constant expression -- "mov ax, SIZE*2+1",
        // "jmp short $+4", "add bx, 1 << 4" -- is worked out here. Only those:
        // an operand that already reads as a number keeps its exact spelling,
        // and parseMem adds up what stands inside [ ].
        const size_t msp = mnemEnd(out);
        if (msp == std::string::npos) return out;
        std::vector<std::string> ops2 = splitOps(out.substr(msp));
        bool folded = false;
        for (std::string& op : ops2) {
            if (op.find_first_of("[]:") != std::string::npos) continue;
            size_t from = 0;                                     // past BYTE, SHORT and the like
            for (;;) {
                size_t e = from;
                while (e < op.size() && isalpha((unsigned char)op[e])) ++e;
                const std::string w = upper(op.substr(from, e - from));
                if (w != "BYTE" && w != "WORD" && w != "SHORT" && w != "NEAR" && w != "PTR") break;
                while (e < op.size() && isspace((unsigned char)op[e])) ++e;
                from = e;
            }
            long long v;
            const std::string x = op.substr(from);
            if (x.empty() || parseNumber(x, v) || x.find_first_of("+-*/%()&|^~<>") == std::string::npos) continue;
            if (!constExpr(x, v)) continue;
            op = op.substr(0, from) + std::to_string(v);
            folded = true;
        }
        if (!folded) return out;
        std::string rebuilt = out.substr(0, msp) + " ";
        for (size_t k = 0; k < ops2.size(); ++k) rebuilt += (k ? ", " : "") + ops2[k];
        return rebuilt;
    };

    // EQU values, from the labels as they stand and each other. Repeated until
    // nothing more resolves, so an EQU may use one defined further down. One
    // still unresolved stands in as 0 for sizing; emit reports it.
    auto resolveEqus = [&]() {
        for (Row& r : rows) r.equDone = false;
        for (int pass = 0; pass < 64; ++pass) {
            bool progress = false;
            for (Row& r : rows) {
                if (r.equName.empty() || r.equDone) continue;
                ExprEval ev(r.equExpr, labels, r.offset, base);
                long long v;
                if (ev.run(v)) { labels[r.equName] = (int)v; r.equDone = true; progress = true; }
            }
            if (!progress) break;
        }
        for (Row& r : rows)
            if (!r.equName.empty() && !r.equDone && !labels.count(r.equName)) labels[r.equName] = 0;
    };

    // How many times a row is repeated, now that `$` and the labels are known.
    auto countReps = [&](Row& r, int at, std::string* why) {
        r.reps = 1;
        r.repsOk = true;
        if (r.times.empty()) return;
        ExprEval ev(r.times, labels, at, base);
        long long v = 0;
        const bool ok = ev.run(v);
        if (r.isAlign) {
            if (!ok || v < 1 || v > 65536) { r.repsOk = false; v = 1; if (why) *why = "ALIGN needs a number from 1 up: " + r.times; }
            r.reps = (int)((v - (at - base) % v) % v);
            return;
        }
        if (!ok || v < 0 || v > 65536) {
            r.repsOk = false;
            if (why) *why = !ev.unknown.empty() ? "unknown symbol: " + ev.unknown
                          : !ok ? "bad count: " + r.times
                          : v < 0 ? "the count came to " + std::to_string(v) + " - the code before it is already longer than that"
                                  : "the count came to " + std::to_string(v) + " - a survivor is at most 512 bytes";
            v = 0;
        }
        r.reps = (int)v;
    };
    // The bytes of one repeat of a data row.
    auto dataLength = [](const Row& r) {
        int n = 0;
        std::string s;
        for (const std::string& item : r.dbItems)
            n += quotedText(item, s) ? (int)((s.size() + (size_t)r.unit - 1) / (size_t)r.unit) * r.unit : r.unit;
        return n;
    };

    // encodeVariants is the expensive part, and the sizing passes and the
    // emit ask it the same (text, address) questions over and over: answer
    // each once per assemble() call.
    std::unordered_map<std::string, std::vector<std::vector<u8>>> encMemo;
    auto encodeMemo = [&](const std::string& text, int at) -> const std::vector<std::vector<u8>>& {
        std::string key = text;
        key.push_back((char)1);   // never in source text
        key += std::to_string(at);
        auto it = encMemo.find(key);
        if (it != encMemo.end()) return it->second;
        return encMemo.emplace(std::move(key), encodeVariants(text, at)).first->second;
    };

    for (int iter = 0; iter < 16; ++iter) {
        bool changed = false;
        labels.clear();
        int at = base;
        for (Row& r : rows) {
            if (r.offset != at) { r.offset = at; changed = true; }
            if (!r.label.empty()) labels[r.label] = at;
            at += r.length;
        }
        resolveEqus();
        at = base;
        for (Row& r : rows) {
            r.offset = at;
            countReps(r, at, nullptr);
            int len = 0;
            if (r.isAlign)   len = r.reps;
            else if (r.isDb) len = r.reps * dataLength(r);
            else if (!r.body.empty()) {
                std::string unk;
                const std::string text = bodyWithLabels(r, iter > 0, &unk);
                for (int k = 0; k < r.reps; ++k) {
                    const std::vector<std::vector<u8>>& v = encodeMemo(text, at + len);
                    // size the encoding we are actually going to emit: a ";$N" line
                    // may pick a longer or shorter one than the canonical form, and
                    // sizing the wrong one shifts every label after it
                    const size_t pk = (r.altIndex > 0 && (size_t)r.altIndex < v.size())
                                    ? (size_t)r.altIndex : 0;
                    len += v.empty() ? 0 : (int)v[pk].size();
                }
            }
            if (len != r.length) { r.length = len; changed = true; }
            at += r.length;
        }
        if (!changed) break;
    }

    // ---- pass 2: emit -----------------------------------------------------
    // the final labels, and EQUs from them
    {
        labels.clear();
        int at = base;
        for (Row& r : rows) {
            r.offset = at;
            if (!r.label.empty()) labels[r.label] = at;
            at += r.length;
        }
        resolveEqus();
    }
    res.bytes.clear();
    for (Row& r : rows) {
        AsmLine al;
        al.line = r.line;
        al.offset = (int)res.bytes.size() + opt.org;
        const int at = (int)res.bytes.size() + base;      // the same place, as the code sees it
        std::string why;
        countReps(r, at, &why);
        if (!r.repsOk) fail(r.line, why);
        if (!r.equName.empty()) {
            if (!r.equDone) {
                ExprEval ev(r.equExpr, labels, r.offset, base);
                long long v;
                // it evaluates now only because the names it waits on are
                // standing in as 0: they wait on it in turn
                const bool cycle = ev.run(v);
                fail(r.line, !ev.unknown.empty()
                    ? ("unknown symbol in EQU: " + ev.unknown)
                    : cycle ? ("EQU depends on itself: " + r.equName + " equ " + r.equExpr)
                            : ("bad EQU value: " + r.equExpr));
            }
        } else if (r.isAlign) {
            res.bytes.insert(res.bytes.end(), (size_t)r.reps, (u8)r.alignFill);
        } else if (r.isDb) {
            std::vector<u8> one;
            for (const std::string& item : r.dbItems) {
                std::string s;
                if (quotedText(item, s)) {
                    one.insert(one.end(), s.begin(), s.end());
                    while (one.size() % (size_t)r.unit && !s.empty()) {
                        if (s.size() % (size_t)r.unit == 0) break;
                        one.push_back(0); s.push_back(0);     // a string fills whole items
                    }
                    continue;
                }
                ExprEval ev(item, labels, at, base);
                long long v = 0;
                if (!ev.run(v)) {
                    static const char* const kName[] = { "", "DB", "DW", "", "DD", "", "", "", "DQ" };
                    fail(r.line, !ev.unknown.empty()
                        ? ("unknown symbol: " + ev.unknown)
                        : ("bad " + std::string(kName[r.unit]) + " value: " + item));
                    v = 0;
                }
                for (int k = 0; k < r.unit; ++k) one.push_back((u8)(((unsigned long long)v >> (8 * k)) & 0xFF));
            }
            for (int k = 0; k < r.reps; ++k) res.bytes.insert(res.bytes.end(), one.begin(), one.end());
        } else if (!r.body.empty()) {
            std::string unk;
            const std::string text = bodyWithLabels(r, true, &unk);
            for (int rep = 0; rep < std::max(1, r.reps); ++rep) {
                const int here = (int)res.bytes.size() + base;
                const std::vector<std::vector<u8>>& v = encodeMemo(text, here);
                if (!v.empty()) {
                    if (r.reps == 0) break;
                    const size_t pick = (r.altIndex > 0 && (size_t)r.altIndex < v.size())
                                      ? (size_t)r.altIndex : 0;
                    if (r.altIndex >= (int)v.size() && rep == 0) {
                        // a ";$N" that names an encoding the instruction does not have
                        fail(r.line, v.size() == 1
                            ? ("this instruction has only one encoding - ;$" + std::to_string(r.altIndex) +
                               " can't pick another (write it without the db and ;$)")
                            : ("this instruction has " + std::to_string(v.size()) + " encodings, ;$0 to ;$" +
                               std::to_string(v.size() - 1) + " - ;$" + std::to_string(r.altIndex) + " isn't one"));
                    }
                    std::vector<u8> enc = v[pick];
                    // `int 0x89`, CWEST's smart-check bomb: a real war only knows
                    // INT 87h, so that is what it assembles to; the place is kept
                    // for the smart check, which plays a copy with CD 89 there.
                    if (enc.size() == 2 && enc[0] == 0xCD && enc[1] == 0x89) {
                        res.smartSites.push_back((int)res.bytes.size() + opt.org);
                        enc[1] = 0x87;
                    }
                    res.bytes.insert(res.bytes.end(), enc.begin(), enc.end());
                    const std::string w = rep == 0 ? lineWarning(text, enc) : std::string();
                    if (!w.empty()) { res.diags.push_back({ r.line, false, w }); res.hasWarning = true; }
                } else {
                    // Every row is visited exactly once here, so this is the place
                    // to complain: a line that encodes to nothing used to be
                    // dropped without a word, shifting everything after it. Say
                    // which rule it broke rather than only that it failed.
                    // a word that looks like a missing label is often code for some
                    // other CPU ("mov eax, 1", "fld st0") -- say that instead
                    const std::string foreign = unk.empty() ? std::string() : foreignReason(r.body);
                    fail(r.line, unk.empty() ? explainFailure(text, here)
                                             : !foreign.empty() ? foreign
                                             : ("unknown symbol: " + unk + " - not a label, an EQU or a register"));
                    break;
                }
            }
        }
        al.length = (int)res.bytes.size() + opt.org - al.offset;
        // what a macro or a %rep wrote out is one stretch of its source line
        if (!res.lines.empty() && res.lines.back().line == al.line &&
            res.lines.back().offset + res.lines.back().length == al.offset)
            res.lines.back().length += al.length;
        else res.lines.push_back(al);
    }
    for (const Row& r : rows)
        if (!r.equName.empty()) {
            AsmSymbol s;
            s.name = r.equName;
            s.line = r.line;
            s.resolved = r.equDone;
            auto it = labels.find(r.equName);
            if (it != labels.end()) s.value = it->second;
            res.equs.push_back(s);
        }
    return res;
}

} // namespace cw
