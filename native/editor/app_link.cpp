/* The editor's API for other mods (hellforge_editor.h): what they ask is done as the editor's own EXPORT, IMPORT and
 * APPLY would. */
#include <algorithm>
#include <deque>
#include "app_internal.h"
#include "hellforge_editor.h"

namespace editorapp
{
constexpr int LINK_ASKED = 8; /* of each mod, so one that asks a lot takes no other mod's room */
constexpr size_t LINK_BARS = 8;

struct Asked { uint32_t ticket, what; int state; HfMod* from; std::string mod, text; };
/* Asked from any thread, answered by Tick: only the queue is shared, so an asker never waits for a frame. */
static SRWLOCK g_linkLock = SRWLOCK_INIT;
static std::deque<Asked> g_asked;
static uint32_t g_ticket;

static std::string ModName(HfMod* mod) { return mod != nullptr ? g_host.api->mod_id(mod) : "a mod"; }

/* Room for one more of the mod's, g_linkLock held: its oldest answer nobody fetched goes. False when all still wait. */
static bool MakeRoom(HfMod* mod)
{
    if (std::count_if(g_asked.begin(), g_asked.end(), [&](const Asked& a) { return a.from == mod; }) < LINK_ASKED) return true;
    auto old = std::find_if(g_asked.begin(), g_asked.end(), [&](const Asked& a) { return a.from == mod && a.state != HF_EDITOR_WAITING; });
    if (old == g_asked.end()) return false;
    g_asked.erase(old);
    return true;
}

constexpr uint32_t LINK_FLAGS = HF_EDITOR_TRY | HF_EDITOR_REPORT | HF_EDITOR_ONE_BACKUP;
static uint32_t KindOf(uint32_t what) { return what & ~LINK_FLAGS; }
static bool Applies(uint32_t what) { return KindOf(what) == HF_EDITOR_MERGE || KindOf(what) == HF_EDITOR_REPLACE; }
static bool RightAsk(uint32_t what) { return Applies(what) || what == HF_EDITOR_READ || what == HF_EDITOR_READ_STAGED; }

static uint32_t LinkAsk(HfMod* mod, uint32_t what, const char* text, uint32_t bytes)
{
    if (!RightAsk(what) || bytes > HF_EDITOR_TEXT_MAX || (bytes > 0 && text == nullptr)) return 0;
    std::string name = ModName(mod);
    AcquireSRWLockExclusive(&g_linkLock);
    uint32_t ticket = 0;
    if (MakeRoom(mod))
    {
        if (++g_ticket == 0) g_ticket = 1;
        ticket = g_ticket;
        g_asked.push_back({ticket, what, HF_EDITOR_WAITING, mod, name, std::string(text != nullptr ? text : "", bytes)});
    }
    ReleaseSRWLockExclusive(&g_linkLock);
    return ticket;
}

static int LinkAnswer(uint32_t ticket, char* text, uint32_t capacity, uint32_t* bytes)
{
    int state = HF_EDITOR_UNKNOWN;
    AcquireSRWLockExclusive(&g_linkLock);
    auto found = std::find_if(g_asked.begin(), g_asked.end(), [&](const Asked& a) { return a.ticket == ticket; });
    if (found != g_asked.end())
    {
        state = found->state;
        if (state != HF_EDITOR_WAITING)
        {
            *bytes = (uint32_t)found->text.size();
            if (text != nullptr && capacity >= *bytes) { memcpy(text, found->text.data(), *bytes); g_asked.erase(found); }
        }
    }
    ReleaseSRWLockExclusive(&g_linkLock);
    return state;
}

/* The mods' requests over the window, in the order they came up; only the first shows. */
constexpr ULONGLONG BAR_STALE_MS = 1000, BAR_ARMED_MS = 600;
struct Bar { HfMod* mod = nullptr; uint32_t id = 0, flags = 0, pressed = 0; std::string text, yes, no; ULONGLONG since = 0, at = 0; };
static std::vector<Bar> g_bars;

static bool BarStale(const Bar& bar) { return GetTickCount64() - bar.at > BAR_STALE_MS; }
static std::string TextOf(const char* text) { return text != nullptr ? text : ""; }

/* The mod's bar, put at the end when it is a new one; g_linkLock held. nullptr: too many. */
static Bar* BarOf(HfMod* mod, uint32_t id)
{
    g_bars.erase(std::remove_if(g_bars.begin(), g_bars.end(), [&](const Bar& b) { return BarStale(b) || (b.mod == mod && b.id != id); }), g_bars.end());
    for (Bar& b : g_bars) if (b.mod == mod) return &b;
    if (g_bars.size() >= LINK_BARS) return nullptr;
    g_bars.emplace_back();
    g_bars.back().mod = mod;
    g_bars.back().id = id;
    return &g_bars.back();
}

static void TakeBarOff(HfMod* mod)
{
    g_bars.erase(std::remove_if(g_bars.begin(), g_bars.end(), [&](const Bar& b) { return b.mod == mod; }), g_bars.end());
}

static uint32_t LinkBar(HfMod* mod, const HfEditorBar* asked)
{
    uint32_t bits = g_windowShown ? HF_EDITOR_OPEN : 0u;
    if (asked != nullptr && asked->size < sizeof *asked) return bits;
    AcquireSRWLockExclusive(&g_linkLock);
    if (asked == nullptr) TakeBarOff(mod);
    else if (Bar* bar = BarOf(mod, asked->id))
    {
        bar->at = GetTickCount64();
        bar->flags = asked->flags;
        bar->text = TextOf(asked->text);
        bar->yes = TextOf(asked->yes);
        bar->no = TextOf(asked->no);
        bits |= bar->pressed;
        bar->pressed = 0;
    }
    ReleaseSRWLockExclusive(&g_linkLock);
    return bits;
}

/* The bar to draw: one that takes another's place, or comes up as the window opens, starts its wait for a click anew. */
static bool FirstBar(Bar* out)
{
    static ULONGLONG drawn;
    static HfMod* mod;
    static uint32_t id;
    ULONGLONG now = GetTickCount64();
    bool any = false;
    AcquireSRWLockExclusive(&g_linkLock);
    for (Bar& b : g_bars)
    {
        if (BarStale(b)) continue;
        if (b.mod != mod || b.id != id || now - drawn > BAR_STALE_MS) b.since = now;
        mod = b.mod; id = b.id; drawn = now;
        *out = b;
        any = true;
        break;
    }
    ReleaseSRWLockExclusive(&g_linkLock);
    return any;
}

static void PressBar(const Bar& pressed, uint32_t button)
{
    AcquireSRWLockExclusive(&g_linkLock);
    for (Bar& b : g_bars) if (b.mod == pressed.mod && b.id == pressed.id) b.pressed = button;
    ReleaseSRWLockExclusive(&g_linkLock);
    if (button == HF_EDITOR_YES && (pressed.flags & HF_EDITOR_YES_CLOSES)) g_host.close();
}

void DrawLinkBar()
{
    Bar bar;
    if (SyncShown() || !FirstBar(&bar)) return;
    const float h = 46, button = 120;
    float buttons = (bar.yes.empty() ? 0 : button + 10) + (bar.no.empty() ? 0 : button + 10);
    float w = std::min(980.0f, g_cv.width - 40), x = floorf(g_cv.width / 2 - g_cv.ox - w / 2), y = 10 - g_cv.oy;
    g_cv.Rect(x - 3, y - 3, w + 6, h + 6, SHADOW, 9);
    g_cv.Rect(x, y, w, h, PANEL_ALT, 9);
    g_cv.Frame(x, y, w, h, GOLD, 10);
    g_cv.Hit(x, y, w, h, ui::Id("link.bar")); /* a click beside the buttons is not the page's under it */
    g_cv.Text(bar.text, x + 18, y + h / 2, Raw(T(SZ_LABEL, TEXT, ui::BODY, ui::LEFT, w - 36 - buttons, 12)));
    uint32_t pressed = 0;
    if (!bar.yes.empty() && Button(bar.yes, {x + w - buttons, y + 7, button, h - 14}, PRIMARY, ui::Id("link.yes"), 10)) pressed = HF_EDITOR_YES;
    if (!bar.no.empty() && Button(bar.no, {x + w - button - 10, y + 7, button, h - 14}, DANGER, ui::Id("link.no"), 10)) pressed = HF_EDITOR_NO;
    /* not a click meant for what was there before it came up */
    if (pressed != 0 && GetTickCount64() - bar.since >= BAR_ARMED_MS) PressBar(bar, pressed);
}

/* The keys with a reset staged, a slot list's once; one the preset set a slot of is not among them. */
static int ResetCount(const StagedFields& came)
{
    std::set<std::string> keys;
    for (auto& p : g_pending)
        if (p.second.reset && !p.first->hd2r.empty() && !came.applied.count(p.first->hd2r[0])) keys.insert(p.first->hd2r[0]);
    return (int)keys.size();
}

static std::string ReportText(const StagedFields& came, int reset)
{
    hfjson::Value root, left;
    root.kind = hfjson::Value::Object;
    left.kind = hfjson::Value::Array;
    for (auto& l : came.left)
    {
        hfjson::Value one;
        one.kind = hfjson::Value::Object;
        one.members.emplace_back("key", hfjson::Value::MakeString(l.first));
        one.members.emplace_back("why", hfjson::Value::MakeString(l.second));
        left.items.push_back(one);
    }
    root.members.emplace_back("applied", hfjson::Value::MakeNumber((double)came.applied.size(), true));
    root.members.emplace_back("reset", hfjson::Value::MakeNumber(reset, true));
    root.members.emplace_back("left", left);
    return hfjson::Write(root);
}

/* What the player had staged, staged again, but for the fields the preset set and resets with nothing left to reset. */
static void StageAgain(const std::map<const Row*, Pend>& staged, const std::set<const Row*>& set)
{
    for (auto& p : staged)
    {
        double saved;
        if (set.count(p.first) || (p.second.reset && !Saved(p.first, &saved))) continue;
        const std::vector<Row*>& same = g_catalog.Siblings(p.first);
        if (std::none_of(same.begin(), same.end(), [&](const Row* s) { return set.count(s) != 0; })) g_pending.insert(p);
    }
}

struct Answered { int state; std::string text, log; }; /* log: the answer in words, whatever the mod asked for */
static Answered Refused(const std::string& why) { return {HF_EDITOR_REFUSED, why, why}; }

/* The preset applied over the saved changes, or instead of them, or only tried. A try stages into an empty g_pending as
 * an apply does, so both say the same, and puts the player's back untouched. */
static Answered ApplyFor(const std::string& text, uint32_t what)
{
    if (Locked()) return Refused("The editor is read-only: this lobby plays with its host's stats");
    const bool tried = (what & HF_EDITOR_TRY) != 0, instead = KindOf(what) == HF_EDITOR_REPLACE;
    hfjson::Value root;
    std::string error;
    if (!hfjson::Parse(text, &root, &error)) return Refused("The preset is not JSON: " + error);
    if (!tried && !BackupPreset(root.GetString("backup_name"), (what & HF_EDITOR_ONE_BACKUP) != 0)) return Refused("A backup of your changes could not be saved, so nothing was applied");
    std::map<const Row*, Pend> staged;
    staged.swap(g_pending);
    g_quiet = tried;
    if (instead) StageResetAll();
    StagedFields came = StageFields(root, !instead);
    int reset = ResetCount(came);
    if (tried) g_pending.swap(staged);
    else
    {
        Apply();
        StageAgain(staged, came.rows);
    }
    g_quiet = false;
    g_markVersion++;
    std::string said = came.said + (!instead && reset ? ", " + std::to_string(reset) + " back to default" : "");
    return {HF_EDITOR_DONE, what & HF_EDITOR_REPORT ? ReportText(came, reset) : said, (tried ? "tried: " : "") + said};
}

static Answered AnswerFor(const Asked& asked)
{
    if (!g_catalogOk) return Refused("The editor has no catalogue: " + g_catalogError);
    if (Applies(asked.what)) return ApplyFor(asked.text, asked.what);
    int written = 0;
    return {HF_EDITOR_DONE, PresetText("HellForge", &written, asked.what == HF_EDITOR_READ_STAGED ? PRESET_STAGED : PRESET_LEFT_OUT), ""};
}

void LinkTick()
{
    Asked next{0, 0, HF_EDITOR_WAITING, nullptr, "", ""};
    AcquireSRWLockShared(&g_linkLock);
    auto waiting = std::find_if(g_asked.begin(), g_asked.end(), [](const Asked& a) { return a.state == HF_EDITOR_WAITING; });
    if (waiting != g_asked.end()) next = *waiting;
    ReleaseSRWLockShared(&g_linkLock);
    if (next.ticket == 0) return;
    Answered answer = AnswerFor(next);
    if (Applies(next.what)) g_host.api->log(g_host.mod, "editor: %s's preset: %s", next.mod.c_str(), answer.log.c_str());
    AcquireSRWLockExclusive(&g_linkLock);
    for (Asked& a : g_asked) if (a.ticket == next.ticket) { a.state = answer.state; a.text.swap(answer.text); }
    ReleaseSRWLockExclusive(&g_linkLock);
}

/* Each of the two only goes up, so their sum moves with either. */
static uint32_t LinkChanges(void) { return localstats::Version() + g_choiceVersion.load(); }

static_assert(IM_COL32(1, 2, 3, 4) == 0x04030201, "HfEditorTheme's colours are 0xAABBGGRR");
constexpr uint32_t THEME_FIRST = offsetof(HfEditorTheme, pending) + sizeof(uint32_t); /* the struct as first shipped */

static int LinkTheme(HfEditorTheme* out)
{
    if (out == nullptr || out->size < THEME_FIRST) return 0;
    const HfEditorTheme theme = {out->size, g_uiScale.load(), PANEL, PANEL_ALT, HEADER, LINE_STRONG, TEXT, DIM, FAINT, INVERSE, GOLD, HOVER, ERROR_, OK, PENDING};
    memcpy(out, &theme, std::min((size_t)out->size, sizeof theme));
    return 1;
}

static void LinkSound(uint32_t kind)
{
    static const sounds::Kind KINDS[] = {sounds::CLICK, sounds::BACK, sounds::APPLY, sounds::ERROR_}; /* HF_EDITOR_SOUND_... */
    if (kind < sizeof KINDS / sizeof KINDS[0]) Sound(KINDS[kind]);
}

static const HfEditorApi g_editorApi = {sizeof(HfEditorApi), LinkAsk, LinkAnswer, LinkBar, LinkChanges, LinkTheme, LinkSound};
} // namespace editorapp

extern "C" HF_MOD_EXPORT const HfEditorApi* hf_editor_api(void) { return &editorapp::g_editorApi; }
