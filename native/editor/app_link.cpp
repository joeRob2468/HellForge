/* The editor's API for other mods (hellforge_editor.h): what they ask is done as the editor's own EXPORT, IMPORT and
 * APPLY would. */
#include <algorithm>
#include <deque>
#include "app_internal.h"
#include "hellforge_editor.h"

namespace editorapp
{
constexpr int LINK_ASKED = 8; /* of each mod, so one that asks a lot takes no other mod's room */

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

static uint32_t KindOf(uint32_t what) { return what & ~(uint32_t)HF_EDITOR_REPORT; }
static bool Applies(uint32_t what) { return KindOf(what) == HF_EDITOR_MERGE || KindOf(what) == HF_EDITOR_REPLACE; }
static bool RightAsk(uint32_t what) { return Applies(what) || what == HF_EDITOR_READ; }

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

/* The preset applied over the saved changes, or instead of them. */
static Answered ApplyFor(const std::string& text, uint32_t what)
{
    if (Locked()) return Refused("The editor is read-only: this lobby plays with its host's stats");
    const bool instead = KindOf(what) == HF_EDITOR_REPLACE;
    hfjson::Value root;
    std::string error;
    if (!hfjson::Parse(text, &root, &error)) return Refused("The preset is not JSON: " + error);
    std::map<const Row*, Pend> staged;
    staged.swap(g_pending);
    if (instead) StageResetAll();
    StagedFields came = StageFields(root, !instead);
    int reset = ResetCount(came);
    Apply();
    StageAgain(staged, came.rows);
    g_markVersion++;
    std::string said = came.said + (!instead && reset ? ", " + std::to_string(reset) + " back to default" : "");
    return {HF_EDITOR_DONE, what & HF_EDITOR_REPORT ? ReportText(came, reset) : said, said};
}

static Answered AnswerFor(const Asked& asked)
{
    if (!g_catalogOk) return Refused("The editor has no catalogue: " + g_catalogError);
    if (Applies(asked.what)) return ApplyFor(asked.text, asked.what);
    int written = 0;
    return {HF_EDITOR_DONE, PresetText("HellForge", &written, true), ""};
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

static const HfEditorApi g_editorApi = {sizeof(HfEditorApi), LinkAsk, LinkAnswer, LinkChanges};
} // namespace editorapp

extern "C" HF_MOD_EXPORT const HfEditorApi* hf_editor_api(void) { return &editorapp::g_editorApi; }
