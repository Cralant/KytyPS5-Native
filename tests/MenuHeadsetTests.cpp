// Kyty's menu and the headset's controllers: it has them for exactly as long as it is open, from the moment it opens, whoever opens it. And its rows of VR:
// "VR headset", "KytyLink" and the settings of the headset's controllers. The real gameMenu.cpp;
// what the test does not reach is left without a definition (nativeGpu.cmake).
#include "graphics/presentation/gameMenu.cpp"

#include <fstream>
#include <unistd.h>

#define CHECK(x)                                                                                                       \
	do {                                                                                                               \
		if (!(x)) {                                                                                                    \
			std::printf("MenuHeadsetTests.cpp:%d: failed: %s\n", __LINE__, #x);                                        \
			std::fflush(stdout);                                                                                       \
			_exit(1);                                                                                                  \
		}                                                                                                              \
	} while (false)

static uint32_t g_held_by = 0;
static int      g_calls   = 0;

namespace Libs::Controller {
void HoldHeadsetPads(uint32_t who, bool on) {
	g_held_by = on ? g_held_by | who : g_held_by & ~who;
	g_calls++;
}
static bool g_used_last = false;
bool        HeadsetPadsUsedLast() { return g_used_last; }
namespace PadProfiles {
static std::string g_title;
const std::string& Title() { return g_title; }
} // namespace PadProfiles
} // namespace Libs::Controller

static bool                 g_uses_one = false;
static Libs::Vr::LinkStatus g_link;
namespace Loader {
bool TitleUsesHeadset() { return g_uses_one; }
} // namespace Loader
namespace Libs::Vr {
LinkStatus OpenXrLinkStatus() { return g_link; }
} // namespace Libs::Vr

namespace Libs::Graphics {
static void Menu() {
	// The one dialog that opens by itself (FallbackNoticeTick), with no event before or after it.
	SetState({Page::FallbackAsk});
	CHECK(GameMenuOpen() && g_held_by == 1u && g_calls == 1);
	SetState({Page::Main}); // from page to page: nobody lets go in between
	SetState({Page::Settings});
	CHECK(g_held_by == 1u && g_calls == 1);
	SetState({});
	CHECK(!GameMenuOpen() && g_held_by == 0u && g_calls == 2);
	SetState({Page::Main}); // the player
	CHECK(g_held_by == 1u);
	SetState({});
	SetState({});
	CHECK(g_held_by == 0u && g_calls == 4);
}

static V2Row Row(void (*rows)(V2Page&)) {
	V2Page p;
	rows(p);
	CHECK(p.rows.size() <= 1);
	return p.rows.empty() ? V2Row {} : std::move(p.rows[0]);
}

static void VrHeadsetRow() {
	const auto root = std::filesystem::temp_directory_path() / ("kyty-menuheadset-" + std::to_string(::getpid()));
	std::filesystem::create_directories(root / "menu");
	std::filesystem::create_directories(root / "vr");
	unsetenv("KYTY_VR_SETTING");
	setenv("KYTY_MENU_SETTINGS", (root / "menu" / "PPSA00001").c_str(), 1);
	const auto write = [&](const char* word) { std::ofstream(root / "vr" / "PPSA00001") << word << "\n"; };
	CHECK(Row(V2VrHeadsetRow).label.empty()); // a game that knows no headset
	g_uses_one = true;
	auto r     = Row(V2VrHeadsetRow);
	CHECK(r.label == "VR headset" && r.value == "Off" && r.can_right && !r.can_left && !r.next);
	r.step(1);
	r = Row(V2VrHeadsetRow);
	CHECK(r.value == "Automatic" && r.can_left && !r.can_right && r.next);
	write("on"); // (what it was called before)
	setenv("KYTY_VR_SETTING", "automatic", 1);
	r = Row(V2VrHeadsetRow);
	CHECK(r.value == "Automatic" && !r.next && r.desc.ends_with("KytyLink is off."));
	Config::ConfigOptions options;
	options.vr_enabled = true;
	Config::Load(options);
	CHECK(Row(V2VrHeadsetRow).desc.find("KytyLink") == std::string::npos);
	r.reset();
	r = Row(V2VrHeadsetRow);
	CHECK(r.value == "Off" && r.next);
	g_uses_one = false;
	CHECK(Row(V2VrHeadsetRow).label == "VR headset"); // set once: the row stays
	std::filesystem::remove_all(root);
}

static void KytyLinkRow() {
	using Kind = Vr::LinkStatus::Kind;
	CHECK(Row(V2KytyLinkRow).label.empty()); // not meant to be open: nothing of it is seen
	g_link = {Kind::Ready, {}};
	auto r = Row(V2KytyLinkRow);
	CHECK(r.label == "KytyLink" && r.value == "Ready" && r.enabled);
	CHECK(!r.can_left && !r.can_right && !r.step && !r.activate && !r.reset); // no switch
	g_link = {Kind::Connected, "Steam Frame"};
	CHECK(Row(V2KytyLinkRow).value == "Connected: Steam Frame");
	g_link = {Kind::Connected, ""}; // (an app that gives no name)
	CHECK(Row(V2KytyLinkRow).value == "Connected");
	g_link = {Kind::NotRunning, "port 5290 cannot be used"};
	r      = Row(V2KytyLinkRow);
	CHECK(r.value == "Not running" && !r.enabled && r.desc == "port 5290 cannot be used");
}

static void HeadsetControllersPage() {
	using R = std::vector<PadRow>;
	CHECK((PadPageRows(Controller::HEADSET_PAD_ID) == R {PadRow::StickZone, PadRow::TriggerStart, PadRow::TriggerEnd, PadRow::Back}));
	Controller::PadProfiles::g_title = "PPSA00001";
	CHECK((PadPageRows(Controller::HEADSET_PAD_ID) == R {PadRow::Scope, PadRow::StickZone, PadRow::TriggerStart, PadRow::TriggerEnd, PadRow::Back}));
}

// The headset's controllers have A, B, X and Y: the hints name those as soon as they were used last, and only then.
static void ButtonNames() {
	const auto named = [](const char* desc, const char* warn) {
		V2Page p;
		V2Row  r;
		r.label = r.value = "Cross: x"; // (a row's own words are not a hint)
		r.desc            = desc;
		p.rows.push_back(r);
		p.warn.emplace_back(warn);
		p = V2Named(std::move(p));
		CHECK(p.rows[0].label == "Cross: x" && p.rows[0].value == "Cross: x");
		return p.rows[0].desc + "|" + p.warn[0];
	};
	const std::string square = std::string(kIconSquare) + " applies. ";
	const std::string plain  = square + "Left / Right: the player. Cross: its settings. Cross: more.|Cross on Decky plugin tries again.";
	const auto        text   = [&] { return named((square + "Left / Right: the player. Cross: its settings. Cross: more.").c_str(), "Cross on Decky plugin tries again."); };
	CHECK(V2IconLetter(V2Icon::Cross) == nullptr && text() == plain);
	Controller::g_used_last = true;
	const auto letter       = [](V2Icon icon) { return std::string(V2IconLetter(icon)); };
	CHECK(letter(V2Icon::Cross) == "A" && letter(V2Icon::Circle) == "B" && letter(V2Icon::Square) == "X" && letter(V2Icon::Triangle) == "Y");
	CHECK(V2IconLetter(V2Icon::L1) == nullptr && V2IconLetter(V2Icon::R1) == nullptr);
	CHECK(text() == "X applies. Left / Right: the player. A: its settings. A: more.|A on Decky plugin tries again.");
	CHECK(named("Double Cross on it, Crossfade: on", "") == "Double A on it, Crossfade: on|");
	Controller::g_used_last = false;
	CHECK(text() == plain);
}

static bool g_hdr = false;
bool        PresentationHdr() noexcept { return g_hdr; }

// The headset's picture has the cards, but neither the sheet that darkens the game behind them nor the HDR page's pattern.
static void ForTheTvOnly() {
	ImGui::CreateContext();
	auto& io       = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.DisplaySize = {1920.0f, 1080.0f};
	io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
	const auto frame = [](auto draw) {
		ImGui::NewFrame();
		TvOnly::NewFrame();
		draw();
		auto*      list  = ImGui::GetBackgroundDrawList();
		const auto count = [list](auto which) { return std::count_if(list->VtxBuffer.begin(), list->VtxBuffer.end(), which); };
		const auto seen  = [](const ImDrawVert& v) { return (v.col & IM_COL32_A_MASK) != 0; };
		const auto edge  = [&seen](const ImDrawVert& v) { return seen(v) && (v.pos.x == 0.0f || v.pos.x == 1920.0f) && (v.pos.y == 0.0f || v.pos.y == 1080.0f); };
		const auto code  = [&seen](const ImDrawVert& v) { return seen(v) && v.uv.x > 2.0f; };
		std::array<long, 6> n {count(seen), count(edge), count(code)};
		TvOnly::TakeOut(*list);
		n[3] = count(seen), n[4] = count(edge), n[5] = count(code);
		ImGui::EndFrame();
		return n;
	};
	const auto card = frame([] { (void)DrawMessageCard({.text = "Save?", .buttons = {"Yes", "No"}}, {1920, 1080}); });
	CHECK(card[1] == 4 && card[4] == 0 && card[3] == card[0] - 4 && card[3] > 100);
	const auto saves = frame([] { (void)DrawSaveListCard("Saves", {{.title = "One"}}, 0, "", {1920, 1080}); });
	CHECK(saves[1] == 4 && saves[4] == 0 && saves[3] == saves[0] - 4);
	g_hdr              = true;
	const auto pattern = frame([] { V2HdrPattern({1920.0f, 1080.0f}, 0); });
	CHECK(pattern[2] == 7 * 4 && pattern[5] == 0 && pattern[3] == 0);
	const auto none = frame([] { ImGui::GetBackgroundDrawList()->AddRectFilled({0.0f, 0.0f}, {1920.0f, 1080.0f}, IM_COL32(0, 0, 0, 150)); });
	CHECK(none[1] == 4 && none[4] == 4); // (nothing is left of the frame before; what is not marked stays)
}
} // namespace Libs::Graphics

int main() {
	Config::Initialize();
	Libs::Graphics::Menu();
	Libs::Graphics::VrHeadsetRow();
	Libs::Graphics::KytyLinkRow();
	Libs::Graphics::HeadsetControllersPage();
	Libs::Graphics::ButtonNames();
	Libs::Graphics::ForTheTvOnly();
	std::puts("menu headset tests passed");
	std::fflush(stdout);
	_exit(0);
}
