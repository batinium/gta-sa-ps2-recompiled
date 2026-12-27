// [sa] CLEO commands of a replacement main.scm (docs/CLEO.md "CLEO commands in main.scm"; SA_SCM_CLEO=0: off). Included
// by sa_cleo.cpp inside its anonymous namespace.
//
// A mod's main.scm runs in the game's own script engine, which has no handler for CLEO's opcodes. The hook on
// CRunningScript::ProcessOneCommand gives each such command to the CLEO executor (run(), one command at a time) working on
// the game's own thread: its locals, its condition flag and the global variables. On top of what `.cs` scripts may do, such
// a thread has memory of its own (the script space, its thread, ALLOCATE_MEMORY), string pointers in number variables, and
// stand-ins for the three PC functions that total conversions use to show their own text.

// the extra commands only main.scm threads run (`.cs` scripts keep their refusal)
const Op kScmOps[] = {
    {0x0A9F, "GET_THIS_SCRIPT_STRUCT", "I", Host},
    {0x0AA5, "CALL_FUNCTION", "nnn*", Host},
    {0x0AA8, "CALL_METHOD_RETURN", "nnnn*", Host},
    {0x0AC8, "ALLOCATE_MEMORY", "nI", Host},
    {0x0AC9, "FREE_MEMORY", "n", Host},
    {0x0AD7, "READ_STRING_FROM_FILE", "nnn", Host},
    {0x0AD8, "WRITE_STRING_TO_FILE", "ns", Host},
    {0x0AD9, "WRITE_FORMATTED_TEXT_TO_FILE", "ns*", Host},
};
const Op *scmOp(uint16_t id)
{
    for (const Op &o : kScmOps)
        if (o.id == id)
            return &o;
    return nullptr;
}

struct Scm
{
    std::shared_ptr<Script> thread; // one for every game thread: files and audio streams are the mod's, as CLEO's are global
    cleoscm::Memory memory;
    cleoscm::VirtualKeys keys;
    cleoscm::EntryWatch watch;
    uint64_t entryFrame = 0; // the last frame a text entry loop was seen
    std::string shown;       // the last text the script copied into a GXT key: what a text entry is editing
    // where that text ends in the script's memory, and the last zero byte the script read: a text entry counts its buffer
    // up to the zero before it starts, so the two meet only when the shown text is the one being edited
    uint32_t shownEnd = 0, zeroRead = 0;
    std::string formOld;     // what stood in the field when the form opened
    unsigned nextKey = 0;
    std::atomic<uint64_t> run{0}, failed{0};
    std::atomic<uint64_t> lines{0}, linesUnknown{0}; // spoken lines whose PC number was turned; those nobody knows here
    std::set<uint32_t> logged; // failures already logged (opcode << 16 | low bits of the address)
    std::mutex formMutex;      // the form's answer arrives on the main thread
    bool formOpen = false, answered = false, saved = false;
    bool asked = false; // the form was opened for the entry loop that runs now
    std::string answer;
} g_scm;

std::vector<cleoscm::Region> scmRegions(const Script &s)
{
    constexpr uint32_t kImage = 200000u + 69000u; // main segment and the mission behind it
    return {{addr::kScriptSpace, kImage, ram() + addr::kScriptSpace},
            {s.gameScript, kSize, ram() + s.gameScript},
            {addr::kMissionLocals, 4096u, ram() + addr::kMissionLocals}};
}
// the C string a number variable points at
bool scmString(Script &s, uint32_t ptr, std::string &out, std::string &err)
{
    if (const std::string *key = g_scm.memory.keyOf(ptr))
    {
        out = g_scm.shown;
        return true;
    }
    if (g_scm.memory.read(scmRegions(s), ptr, out))
        return true;
    return err = fmt<512>("string pointer 0x%X is not memory of this script", ptr), false;
}
bool scmPutString(Script &s, uint32_t ptr, const std::string &t, std::string &err)
{
    if (const std::string *key = g_scm.memory.keyOf(ptr))
    {
        g_scm.shown = t;
        sa::textmod::setRuntime(*key, t);
        return true;
    }
    if (g_scm.memory.write(scmRegions(s), ptr, t))
        return true;
    return err = fmt<512>("string pointer 0x%X is not memory of this script", ptr), false;
}

// one of the game's own text commands, next frame, on a blank thread: 00BA / 00BB / 00BC key time flag, 03E5 key
void scmGameText(uint16_t opc, const std::string &text, uint32_t ms, uint32_t style)
{
    char key[8] = {};
    std::snprintf(key, sizeof key, "SAC%04u", g_scm.nextKey++ % 8u);
    sa::textmod::setRuntime(key, text);
    std::array<uint8_t, 24> code{};
    std::memcpy(code.data(), &opc, 2);
    code[2] = 0x09;
    std::memcpy(code.data() + 3, key, 8);
    if (opc != 0x03E5)
    {
        code[11] = code[16] = 0x01;
        std::memcpy(code.data() + 12, &ms, 4);
        std::memcpy(code.data() + 17, &style, 4);
    }
    trainer::postGuest([code](uint32_t scratch, uint32_t, int stage) {
        trainer::GuestStep gs;
        if (stage > 0 || !inRam(scratch, 0x3F0))
            return gs;
        const uint32_t at = scratch + kScratchCode, script = scratch + kScratchScript;
        std::memset(ram() + at, 0, kWindow);
        std::memcpy(ram() + at, code.data(), code.size());
        std::memset(ram() + script, 0, kSize);
        std::memcpy(ram() + script + kOffName, "cleotxt", 7);
        ram()[script + kOffActive] = 1;
        w32(script + kOffBaseIp, at);
        w32(script + kOffIp, at);
        gs.done = false;
        gs.addr = addr::kFnProcessOneCommand;
        gs.a[0] = script;
        return gs;
    });
}

// a pad or a touch screen has no keys for the script's entry loop: the host's text form types for it
void scmOpenForm(cleoscm::EntryWatch::Kind kind)
{
    // only this field's text: erasing another field's would step back out of this one
    const bool fresh = kind == cleoscm::EntryWatch::Text && g_scm.shownEnd && g_scm.shownEnd == g_scm.zeroRead;
    std::string old = fresh ? g_scm.shown : std::string();
    while (!old.empty() && old.back() == '_') // the cursor mark a Backspace leaves; spaces are characters
        old.pop_back();
    ui::textform::Form f;
    f.title = kind == cleoscm::EntryWatch::Text ? "ENTER TEXT" : "ENTER A NUMBER";
    f.fields.push_back({kind == cleoscm::EntryWatch::Text ? "Text" : "Number", old, kind == cleoscm::EntryWatch::Text ? 99 : 6, false});
    f.saveLabel = "OK";
    f.onSave = [](const std::vector<std::string> &v) {
        std::lock_guard<std::mutex> lock(g_scm.formMutex);
        g_scm.answer = v.empty() ? std::string() : v[0];
        g_scm.saved = true;
    };
    f.onClose = [] {
        std::lock_guard<std::mutex> lock(g_scm.formMutex);
        g_scm.answered = true;
    };
    {
        std::lock_guard<std::mutex> lock(g_scm.formMutex);
        g_scm.formOpen = true;
        g_scm.answered = g_scm.saved = false;
        g_scm.answer = g_scm.formOld = old;
    }
    ui::textform::requestForm(std::move(f));
}
bool scmKeyDown(Script &s, uint32_t vk)
{
    std::unique_lock<std::mutex> lock(g_scm.formMutex);
    if (g_scm.formOpen && g_scm.answered)
    {
        g_scm.formOpen = false;
        const std::string &old = g_scm.formOld;
        const bool number = g_scm.watch.digits && !g_scm.watch.letters;
        // unchanged or cancelled: only Enter; else erase what stands there. A text loop may step back past the start of its
        // buffer (DYOM's does), so exactly one Backspace a character; a number loop stops at empty, so a number's can be more
        std::deque<cleoscm::Key> q{{cleoscm::kVkEnter, false}};
        if (g_scm.saved && (number ? !g_scm.answer.empty() : g_scm.answer != old))
            q = cleoscm::typedKeys(number ? 8 : old.size(), g_scm.answer);
        g_scm.keys.set(std::move(q), g_frame);
        g_scm.shown.clear();
    }
    const bool typing = g_scm.keys.busy();
    const bool typed = g_scm.keys.test(vk, g_frame);
    if (typing && !g_scm.keys.busy())
        g_scm.asked = false; // our Enter was taken: the next field's loop may start at once (a cancelled one does)
    const auto kind = g_scm.watch.saw(vk, g_frame);
    if (kind != cleoscm::EntryWatch::None)
    {
        if (!g_scm.entryFrame || g_frame - g_scm.entryFrame > 10) // the loop started (again): the form may open once
            g_scm.asked = false;
        g_scm.entryFrame = g_frame;
        static const bool form = sa_env::defaultOn("SA_SCM_TEXTFORM");
        if (form && !g_scm.asked && !g_scm.formOpen && !g_scm.keys.busy() && controls::padUsedLast())
        {
            g_scm.asked = true;
            lock.unlock();
            scmOpenForm(kind);
            return false;
        }
    }
    if (g_scm.formOpen || g_scm.keys.busy())
        return typed;
    return typed || scriptKeyDown(s, vk);
}

// 1: done here, 0: not one of these (run()'s own switch), -1: failed (err)
int scmCommand(Script &s, uint16_t id, const std::vector<Opd> &a, bool notFlag, std::string &err)
{
    auto val = [&](size_t i, uint32_t &v) { return i < a.size() && eval(s, a[i], v, err); };
    auto str = [&](size_t i, std::string &t) { return i < a.size() && text(s, a[i], t, err); };
    auto put = [&](size_t i, uint32_t v) { return i < a.size() && writeVar(s, a[i], v, err); };
    uint32_t x = 0, y = 0;
    switch (id)
    {
    case 0x004E: case 0x0A92: case 0x0A93: case 0x0A94: case 0x0AA0: case 0x0AA1: case 0x0AB1: case 0x0AB2: case 0x0ABA:
        err = "not available in main.scm (the game's own threads)";
        return -1;
    case 0x0A9F:
        return put(0, s.gameScript) ? 1 : -1;
    case 0x0AB0:
        if (!val(0, x))
            return -1;
        setCond(s, scmKeyDown(s, x), notFlag);
        return 1;
    case 0x0A8C: case 0x0A8D: // the script's own memory; anything else goes to the PC memory table below
    {
        const bool rd = id == 0x0A8D;
        uint32_t at = 0, size = 0, v = 0;
        if (!val(0, at) || !val(1, size) || (!rd && !val(2, v)))
            return -1;
        if (size != 1 && size != 2 && size != 4)
            return 0;
        uint8_t *p = g_scm.memory.at(scmRegions(s), at, size);
        if (!p)
            return 0;
        if (!rd)
        {
            std::memcpy(p, &v, size);
            return 1;
        }
        // a script may read its own instruction pointer: on the PC it stands behind the inputs when the value is read
        if (a.size() < 4)
            return err = "operands missing", -1;
        w32(s.gameScript + kOffIp, static_cast<uint32_t>(s.codeAt - ram()) + a[3].pos);
        v = 0;
        std::memcpy(&v, g_scm.memory.at(scmRegions(s), at, size), size);
        if (size == 1 && !v)
            g_scm.zeroRead = at;
        return put(3, v) ? 1 : -1;
    }
    case 0x0AC8:
    {
        if (!val(0, x))
            return -1;
        const uint32_t p = g_scm.memory.alloc(x);
        setCond(s, p != 0, notFlag);
        return put(1, p) ? 1 : -1;
    }
    case 0x0AC9:
        return 1; // the blocks stay: a new game allocates again, 1 MB in all
    case 0x0AA5: // address, count, pop, arguments as written
    {
        if (!val(0, x))
            return -1;
        if (x == addr::pc::kStrcpy || x == addr::pc::kStrcpy101) // string copy (v1.0 / v1.01): second argument into the first
        {
            std::string t;
            if (a.size() < 5 || !val(3, y) || !str(4, t) || !scmPutString(s, y, t, err))
                return -1;
            uint32_t from = 0;
            g_scm.shownEnd = val(4, from) ? from + static_cast<uint32_t>(t.size()) : 0;
            return 1;
        }
        if (x == addr::pc::kSetHelpMessage || x == addr::pc::kSetHelpMessage101) // CHud::SetHelpMessage(text, quick, forever, brief): the text is last
        {
            std::string t;
            if (a.size() < 4 || !str(a.size() - 1, t))
                return -1;
            scmGameText(0x03E5, t, 0, 0);
            return 1;
        }
        return err = fmt<512>("PC function 0x%X has no stand-in", x), -1;
    }
    case 0x0AA8: // address, object, count, pop, arguments, result
    {
        if (!val(0, x))
            return -1;
        std::string key;
        if ((x != addr::pc::kGetGxtString && x != addr::pc::kGetGxtString101) || a.size() < 6) // CText::Get (v1.0 / v1.01)
            return err = fmt<512>("PC function 0x%X has no stand-in", x), -1;
        if (!str(4, key))
            return -1;
        const uint32_t token = g_scm.memory.token(key);
        return token && put(a.size() - 1, token) ? 1 : -1;
    }
    case 0x0ADE:
        if (a.size() > 1 && isNumberVar(a[1].type)) // the PC hands out a pointer to its own text
            return err = "only into a string variable", -1;
        return 0;
    case 0x0AD7: case 0x0AD8: case 0x0AD9:
    {
        if (!val(0, x))
            return -1;
        auto it = s.files.find(static_cast<int>(x));
        if (it == s.files.end())
            return err = "file handle not open", -1;
        std::fstream &f = it->second->io;
        if (id == 0x0AD7) // fgets: one line of at most size - 1 characters
        {
            uint32_t to = 0, size = 0;
            if (!val(1, to) || !val(2, size))
                return -1;
            std::string line;
            const bool got = static_cast<bool>(std::getline(f, line));
            f.clear();
            while (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (size && line.size() > size - 1)
                line.resize(size - 1);
            setCond(s, got, notFlag);
            return !got || scmPutString(s, to, line, err) ? 1 : -1;
        }
        std::string t, out;
        if (!str(1, t))
            return -1;
        if (id == 0x0AD9)
        {
            if (!format(s, t, a, 2, out, err))
                return -1;
            t = out;
        }
        const auto pos = f.tellp();
        if (fileFull(s.modDir, pos, t.size()))
            return err = "no room for the file", -1;
        f << t;
        f.flush();
        return 1;
    }
    case 0x0ACA: case 0x0ACB: case 0x0ACC: case 0x0ACD: case 0x0ACE: case 0x0ACF: case 0x0AD0: case 0x0AD1:
    {
        const bool formatted = id >= 0x0ACE;
        const bool big = id == 0x0ACB || id == 0x0ACF, help = id == 0x0ACA || id == 0x0ACE;
        std::string f, out;
        uint32_t ms = 0, style = 1;
        if (!str(0, f) || (!help && !val(1, ms)) || (big && !val(2, style)))
            return -1;
        if (!formatted)
            out = f;
        else if (!format(s, f, a, help ? 1 : big ? 3 : 2, out, err))
            return -1;
        scmGameText(help ? 0x03E5 : big ? 0x00BA : (id == 0x0ACC || id == 0x0AD0) ? 0x00BB : 0x00BC, out, ms, style);
        return 1;
    }
    case 0x0ADF:
    {
        std::string k, t;
        if (!str(0, k) || !str(1, t))
            return -1;
        sa::textmod::setRuntime(k, t);
        return 1;
    }
    case 0x0AE0:
    {
        std::string k;
        if (!str(0, k))
            return -1;
        sa::textmod::removeRuntime(k);
        return 1;
    }
    default:
        return 0;
    }
}

// the script thread of the mod whose main.scm runs; nullptr: the disc's script
std::shared_ptr<Script> scmThread()
{
    if (g_scm.thread)
        return g_scm.thread;
    auto *md = mods::current();
    if (!md)
        return nullptr;
    const std::string mod = md->looseMod("DATA/SCRIPT/MAIN.SCM");
    if (mod.empty())
        return nullptr;
    for (const auto &e : md->enabledMods())
        if (e.name == mod)
        {
            auto s = std::make_shared<Script>();
            s->mod = e.name;
            s->modDir = e.dir;
            s->file = e.dir / "data" / "script" / "main.scm";
            s->rel = "data/script/main.scm";
            s->gameThread = true;
            gtasa::achievements::ruleHit("cleo-script");
            logLine(s->who(), "its CLEO commands run here (SA_SCM_CLEO=0: off)");
            return g_scm.thread = s;
        }
    return nullptr;
}

// One CLEO command of a game thread (script = CRunningScript). Returns ProcessOneCommand's answer: 0 go on, 1 the thread waits.
uint32_t scmStep(Script &s, uint32_t script)
{
    const uint32_t ip = r32(script + kOffIp);
    constexpr uint32_t kWide = 0x400u;
    const bool mission = ram()[script + 0xDC] != 0;
    s.gameScript = script;
    s.codeAt = ram() + ip;
    s.codeSize = std::min<uint32_t>(kWide, kRamSize - ip);
    s.ip = 0;
    s.steps = 0;
    s.done = false;
    s.why.clear();
    std::memcpy(s.st, ram() + script, kSize);
    s.guestLocals = reinterpret_cast<uint32_t *>(ram() + (mission ? addr::kMissionLocals : script + kOffLocals));
    s.localCount = mission ? 1024u : static_cast<uint32_t>(kLocals);
    const Step r = run(s, 0);
    g_scm.run.fetch_add(1, std::memory_order_relaxed);
    ram()[script + kOffCond] = s.st[kOffCond];
    std::memcpy(ram() + script + kOffLogicalOp, s.st + kOffLogicalOp, 2);
    if (r == Step::Next)
    {
        w32(script + kOffIp, ip + s.ip);
        return 0;
    }
    g_scm.failed.fetch_add(1, std::memory_order_relaxed);
    uint16_t raw = 0;
    std::memcpy(&raw, ram() + ip, 2);
    const uint16_t id = raw & 0x7FFF;
    // skip the command when its length is known, else park the thread: running into operand bytes would crash the game
    const Op *op = scmOp(id);
    if (!op)
        op = findOp(id);
    std::vector<Opd> a;
    uint32_t len = 0;
    std::string err;
    const bool known = op && decodeAt(s.code(), 0, *op, a, len, err);
    if (g_scm.logged.size() < 64 && g_scm.logged.insert(ip).second)
        logLine(s.who(), fmt<512>("main.scm at %u: opcode %04X %s: %s: %s", ip - addr::kScriptSpace, id, op ? op->name : "",
                                  s.why.empty() ? "not supported" : s.why.c_str(), known ? "skipped" : "this thread stops"));
    if (known)
    {
        w32(script + kOffIp, ip + len);
        return 0;
    }
    w32(script + kOffIp, ip);
    w32(script + kOffWake, 0x7FFFFFFFu);
    return 1;
}

// [sa] Spoken lines of a PC main.scm: its own threads ask for them by the PC's numbers too (sa_cleo_lines.h). The number is turned where
// the game takes it: 03CF's line and the three of a conversation's node (0A18, 0A3C). A command of a `.cs` script has been turned already
// (run()), so only the game's own threads count. SA_CLEO_PC_LINES=0: off
bool g_ownThread = false; // the command that runs now is one of the game's own threads
bool scmPcLines()
{
    static const bool pc = [] {
        auto *md = mods::current();
        const std::vector<uint8_t> d = g_pcLines && md ? md->looseBytes("DATA/SCRIPT/MAIN.SCM") : std::vector<uint8_t>();
        const bool yes = cleolines::pcNumbers(d.data(), d.size());
        if (!d.empty())
            std::fprintf(stderr, "[sa-cleo] this mod's main.scm numbers the spoken lines as %s\n", yes ? "the PC does: turned into this disc's" : "this disc does");
        return yes;
    }();
    return pc;
}
void turnLine(R5900Context *ctx, int reg, uint32_t to)
{
    if (const uint32_t from = GPR_U32(ctx, reg); from != to)
    {
        SET_GPR_U32(ctx, reg, to);
        g_scm.lines.fetch_add(1, std::memory_order_relaxed);
        if (!to && g_scm.linesUnknown.fetch_add(1, std::memory_order_relaxed) < 16)
            std::fprintf(stderr, "[sa-cleo] main.scm: spoken line %d has no number on this disc: not said\n", static_cast<int32_t>(from));
    }
}
PS2Runtime::RecompiledFunction g_lineOrig = nullptr, g_nodeOrig = nullptr;
PS2_GUEST_CC void scmLineHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // CAudioEngine::PreloadMissionAudio(this, slot, line)
{
    if (ctx->pc == addr::byfile::missionwait::kFnPreload && g_ownThread && scmPcLines())
        turnLine(ctx, 6, cleolines::consoleLine(GPR_U32(ctx, 6)));
    g_lineOrig(rdram, ctx, runtime);
}
PS2_GUEST_CC void scmNodeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // CConversations::SetUpConversationNode(text x 3, line x 3)
{
    if (ctx->pc == addr::kFnConversationNode && g_ownThread && scmPcLines())
        for (int reg = 7; reg <= 9; ++reg)
            turnLine(ctx, reg, cleolines::consoleReply(GPR_U32(ctx, reg)));
    g_nodeOrig(rdram, ctx, runtime);
}

PS2Runtime::RecompiledFunction g_scmOrig = nullptr;
PS2_GUEST_CC void scmHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc == addr::kFnProcessOneCommand && !g_sessionOff.load(std::memory_order_relaxed))
    {
        const uint32_t script = GPR_U32(ctx, 4);
        g_ownThread = script - addr::kScriptsArray < addr::kScriptsCount * kSize;
        if (inRam(script, kSize))
            if (const uint32_t ip = r32(script + kOffIp); inRam(ip, 2))
            {
                uint16_t raw = 0;
                std::memcpy(&raw, rdram + ip, 2);
                // 0000 - 0A49 are the game's; the .cs host only ever sends it those
                if ((raw & 0x7FFF) >= 0x0A4A)
                    if (auto s = scmThread())
                    {
                        const uint32_t v = scmStep(*s, script);
                        SET_GPR_U32(ctx, 2, v);
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
            }
    }
    g_scmOrig(rdram, ctx, runtime);
}
