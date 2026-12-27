// [sa] Addresses a CLEO script gets from its own commands (included by sa_cleo.cpp inside its namespaces).
//
// On the PC a script's bytes, its variables and the blocks it allocates are ordinary memory, and scripts pass addresses of them around:
// GET_LABEL_POINTER, GET_VAR_POINTER, GET_THIS_SCRIPT_STRUCT, ALLOCATE_MEMORY. Here they live in the host, so a script gets a number above the
// game's memory that stands for them, and the commands that take an address look it up (scriptMemory). Nothing else answers to these numbers.
constexpr uint32_t kAtScripts = 0x60000000u, kAtHeap = 0x62000000u, kAtFunctions = 0x6F000000u, kAtLabels = 0x70000000u; // all positive: scripts compare them with 0
constexpr uint32_t kPointerSlots = 256, kStructStep = 0x100u, kLabelStep = 1u << 20, kHeapAll = 128u << 20;
constexpr uint32_t kLibUrbanize = 0x10u, kLibCleoPlus = 0x11u; // GET_LOADED_LIBRARY's numbers
std::weak_ptr<Script> g_pointerOf[kPointerSlots];
struct HeapBlock
{
    std::vector<uint8_t> bytes;
    uint64_t owner = 0;
};
std::map<uint32_t, HeapBlock> g_heap;
uint32_t g_heapNext = kAtHeap;

// the script's place in the table (made at its first use), -1: none is free, or a thread of the game's own script
int pointerSlot(Script &s)
{
    if (s.gameThread)
        return -1;
    if (s.slot < 0)
        for (uint32_t i = 0; i < kPointerSlots && s.slot < 0; ++i)
            if (g_pointerOf[i].expired())
            {
                g_pointerOf[i] = s.weak_from_this();
                s.slot = static_cast<int>(i);
            }
    return s.slot;
}
uint32_t structPointer(Script &s)
{
    const int i = pointerSlot(s);
    return i < 0 ? 0 : kAtScripts + static_cast<uint32_t>(i) * kStructStep;
}

// the bytes a number from this file stands for, null when it is none or n bytes do not fit. A script inside CLEO_CALL has the call's own
// variables in place of its own: another script means the ones it has outside
uint8_t *scriptMemory(const Script &asks, uint32_t at, uint32_t n)
{
    if (at >= kAtLabels && at < 0x80000000u)
    {
        const auto o = g_pointerOf[(at - kAtLabels) / kLabelStep].lock();
        const uint32_t off = (at - kAtLabels) % kLabelStep;
        return o && o->image && off < o->image->size() && n <= o->image->size() - off ? o->image->data() + off : nullptr;
    }
    if (at >= kAtScripts && at < kAtScripts + kPointerSlots * kStructStep)
    {
        const auto o = g_pointerOf[(at - kAtScripts) / kStructStep].lock();
        const uint32_t off = (at - kAtScripts) % kStructStep;
        if (!o || off + n > kOffLocals + 4u * kLocals)
            return nullptr;
        if (off >= kOffLocals && off + n <= kOffLocals + 4u * 32u && !o->calls.empty() && o.get() != &asks)
            return reinterpret_cast<uint8_t *>(o->calls.front().locals) + (off - kOffLocals);
        return o->st + off;
    }
    if (at >= kAtHeap && at < kAtFunctions)
    {
        auto it = g_heap.upper_bound(at);
        if (it == g_heap.begin())
            return nullptr;
        --it;
        const uint32_t off = at - it->first;
        return off < it->second.bytes.size() && n <= it->second.bytes.size() - off ? it->second.bytes.data() + off : nullptr;
    }
    return nullptr;
}
bool isScriptAddress(uint32_t at) { return at >= kAtScripts && at < 0x80000000u; }
bool textAt(const Script &s, uint32_t at, std::string &out)
{
    out.clear();
    for (uint32_t i = 0; i < 255; ++i)
    {
        const uint8_t *p = scriptMemory(s, at + i, 1);
        if (!p)
            return i != 0;
        if (!*p)
            return true;
        out += static_cast<char>(*p);
    }
    return true;
}

uint32_t allocate(const Script &s, uint32_t size, std::string &err)
{
    size_t all = 0;
    for (const auto &b : g_heap)
        all += b.second.bytes.size();
    if (!size || size > kHeapAll || all + size > kHeapAll)
        return err = fmt<512>("a block of %u bytes (128 MB for all scripts)", size), 0;
    const uint32_t step = (size + 31u) & ~15u;
    if (g_heapNext + step >= kAtFunctions) // after hundreds of MB: from the start again when everything was given back
    {
        if (!g_heap.empty())
            return err = "no address left for a block", 0;
        g_heapNext = kAtHeap;
    }
    const uint32_t at = g_heapNext;
    g_heapNext += step;
    g_heap[at] = {std::vector<uint8_t>(size), s.serial};
    return at;
}

// one read or write at base + offset: the script's own memory, else the table of the PC's fields (sa_cleo_memshim.cpp)
bool memoryAccess(Script &s, uint32_t at, uint32_t size, uint32_t &v, bool write, std::string &err)
{
    if (size != 1 && size != 2 && size != 4)
        return err = fmt<512>("memory access of %u bytes", size), false;
    if (isScriptAddress(at))
    {
        uint8_t *p = scriptMemory(s, at, size);
        if (!p)
            return err = fmt<512>("address 0x%X is outside the script's memory", at), false;
        if (!write)
            v = 0;
        std::memcpy(write ? static_cast<void *>(p) : &v, write ? static_cast<const void *>(&v) : p, size);
        return true;
    }
    const memshim::Guest g{ram(), kRamSize};
    std::string what;
    if (uint32_t off = 0; g_memshim) // [sa] main.scm's global variables at the PC's ScriptSpace: the console's variable of the same meaning
    {
        bool pcNumbers = false;
        for (const auto &o : g_scripts)
            pcNumbers = pcNumbers || (o->gameThread && !o->done);
        const memshim::Res sv = memshim::scriptVariable(at, size, pcNumbers, off, what);
        if (sv == memshim::Res::Refused)
            return err = fmt<512>("refused: %s 0x%X: %s", write ? "write to" : "read of", at, what.c_str()), false;
        if (sv == memshim::Res::Ok)
        {
            if (off + size > kGlobalLimit)
                return err = fmt<512>("refused: 0x%X: %s is past the variables", at, what.c_str()), false;
            if (write && !s.access)
                return err = std::string("writes a game script variable: ") + kAccessOff, false;
            const uint32_t to = addr::kScriptSpace + off;
            if (!write)
                v = 0;
            std::memcpy(write ? static_cast<void *>(ram() + to) : &v, write ? static_cast<const void *>(&v) : ram() + to, size);
            if (s.shimLogged.size() < 64 && s.shimLogged.insert((write ? "w" : "r") + what).second)
                logLine(s.who(), fmt<512>("memshim: %s 0x%X (%u bytes) = %s", write ? "write" : "read", at, size, what.c_str()));
            return true;
        }
    }
    const memshim::Res r = write ? memshim::write(g, at, size, v, what) : memshim::read(g, s.shim, at, size, v, what);
    if (r != memshim::Res::Ok)
    {
        shimCount(g_shimMisses, fmt<512>("%s 0x%X (%u): ", write ? "write" : "read", at, size) + what);
        return err = fmt<512>("refused: %s 0x%X (%u bytes): %s (PC memory compatibility table, docs/CLEO.md)", write ? "write to" : "read of", at, size, what.c_str()), false;
    }
    shimCount(g_shimHits, (write ? "write " : "read ") + what);
    if (s.shimLogged.size() < 64 && s.shimLogged.insert((write ? "w" : "r") + what).second && s.part.empty())
        logLine(s.who(), fmt<512>("memshim: %s 0x%X (%u bytes) = %s", write ? "write" : "read", at, size, what.c_str()));
    return true;
}

// the commands themselves: 1 done, 0 not one of them, -1 err is set
int pointerCommand(Script &s, uint16_t id, const std::vector<Opd> &a, bool notFlag, std::string &err)
{
    uint32_t x = 0;
    const auto put = [&](const Opd &o, uint32_t v) { return writeVar(s, o, v, err) ? 1 : -1; };
    const auto noSlot = [&] { return err = "too many scripts use addresses", -1; };
    switch (id)
    {
    case 0x0A9F: // GET_THIS_SCRIPT_STRUCT
        return (x = structPointer(s)) ? put(a[0], x) : noSlot();
    case 0x0AAA: // GET_SCRIPT_STRUCT_NAMED
    {
        std::string name;
        if (!text(s, a[0], name, err))
            return -1;
        for (const auto &o : g_scripts)
        {
            char n[9] = {};
            std::memcpy(n, o->st + kOffName, 8);
            if (!o->done && lower(n) == lower(name.substr(0, 7)))
                x = structPointer(*o);
        }
        return put(a[1], x);
    }
    case 0x0AC6: // GET_LABEL_POINTER
    {
        const uint32_t off = jumpTarget(a[0].raw);
        const int i = pointerSlot(s);
        if (i < 0)
            return noSlot();
        if (off >= s.image->size() || off >= kLabelStep)
            return err = off >= kLabelStep ? "no address for a label past the first MB of a script" : "label outside the script", -1;
        return put(a[1], kAtLabels + static_cast<uint32_t>(i) * kLabelStep + off);
    }
    case 0x0AC7: // GET_VAR_POINTER
    {
        Loc l;
        if (!locate(s, a[0], l, err))
            return -1;
        if (l.global)
            return put(a[1], addr::kScriptSpace + l.at);
        return (x = structPointer(s)) ? put(a[1], x + kOffLocals + 4 * l.at) : noSlot();
    }
    case 0x0AC8: // ALLOCATE_MEMORY
        return eval(s, a[0], x, err) && (x = allocate(s, x, err)) ? put(a[1], x) : -1;
    case 0x0AC9: // FREE_MEMORY
        if (!eval(s, a[0], x, err))
            return -1;
        g_heap.erase(x);
        return 1;
    case 0x0D2E: case 0x0D2F: // SET / GET_SCRIPT_VAR: a script that ended meanwhile has no variables, the answer is 0
    {
        uint32_t i = 0, v = 0;
        if (!eval(s, a[0], x, err) || !eval(s, a[1], i, err) || (id == 0x0D2E && !eval(s, a[2], v, err)))
            return -1;
        uint8_t *p = i < static_cast<uint32_t>(kLocals) ? scriptMemory(s, x + kOffLocals + 4 * i, 4) : nullptr;
        if (id == 0x0D2E)
            return p ? (std::memcpy(p, &v, 4), 1) : 1;
        if (p)
            std::memcpy(&v, p, 4);
        return put(a[2], v);
    }
    case 0x0AA4: // GET_DYNAMIC_LIBRARY_PROCEDURE name library -> function
    {
        std::string name;
        if (!text(s, a[0], name, err) || !eval(s, a[1], x, err))
            return -1;
        const bool have = x == kLibUrbanize ? g_urbanize.has(name) : x == kLibCleoPlus && lower(name) == "getcleoplusversion";
        uint32_t f = 0;
        if (have)
        {
            const auto it = std::find(g_functions.begin(), g_functions.end(), name);
            f = kAtFunctions + static_cast<uint32_t>(it - g_functions.begin());
            if (it == g_functions.end())
                g_functions.push_back(name);
        }
        setCond(s, have, notFlag);
        return put(a[2], f);
    }
    case 0x0AA6: // [sa] CALL_METHOD address struct count pop values ...: only a PC method the console has (sa_cleo_ext.cpp pcMethod)
    {
        uint32_t want = 0;
        if (!eval(s, a[0], x, err))
            return -1;
        if (plus::pcMethod(x, want))
            return 0;
        return err = fmt<512>("refused: 0x%X %s", x, denyWhy(id)), -1;
    }
    case 0x0AA5: case 0x0AA7: // CALL_FUNCTION(_RETURN) function count pop values ... -> result
    {
        uint32_t n = 0;
        if (!eval(s, a[0], x, err) || !eval(s, a[1], n, err))
            return -1;
        // two functions of the PC game that scripts call because no command does it, done here (dup-ok: addresses of the PC game)
        if (id == 0x0AA7 && (x == 0x572400u || x == 0x5674E0u) && a.size() > 3 + n)
        {
            if (x == 0x5674E0u) // CWorld::ProcessVerticalLine: what is under a point. Always nothing
                return put(a[3 + n], 0);
            // CTheZones::GetZoneInfo(position, zone*): the last argument comes first. The answer is a copy
            uint32_t at = 0, box = 0;
            float p[3];
            if (n != 2 || !eval(s, a[4], at, err))
                return err = "bad parameter count", -1;
            const uint8_t *from = scriptMemory(s, at, 12);
            if (!from || !(box = s.zoneBlock ? s.zoneBlock : allocate(s, addr::byfile::cleoext::kZoneInfoBytes, err)))
                return err = "refused: no position", -1;
            s.zoneBlock = box;
            std::memcpy(p, from, 12);
            plus::gangStrengths({ram(), kRamSize}, p, scriptMemory(s, box, addr::byfile::cleoext::kZoneInfoBytes));
            return put(a[3 + n], box);
        }
        if (uint32_t want = 0; plus::pcFunction(x, want)) // [sa] a PC function the console game has too: sa_cleo_ext.cpp runs it
            return 0;
        if (x < kAtFunctions || x - kAtFunctions >= g_functions.size())
            return err = fmt<512>("refused: 0x%X %s", x, denyWhy(id)), -1;
        if (n > 16 || a.size() < 3 + n + (id == 0x0AA7))
            return err = "bad parameter count", -1;
        std::vector<uint32_t> args(n);
        for (uint32_t i = 0; i < n; ++i)
            if (!eval(s, a[3 + i], args[i], err))
                return -1;
        const std::string &name = g_functions[x - kAtFunctions];
        const uint32_t r = lower(name) == "getcleoplusversion"
                               ? (1u << 24 | 2u << 16) // 1.2.0.0, the version whose commands docs/CLEO.md lists
                               : g_urbanize.call(name, args, {ram(), kRamSize}, r32(addr::kTimerMs), [&s](uint32_t at, std::string &t) { return textAt(s, at, t); });
        return id == 0x0AA7 ? put(a[3 + n], r) : 1;
    }
    default:
        return 0;
    }
}
