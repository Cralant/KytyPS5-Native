// Calls our system libraries with the arguments a real console was called with and compares the answers.
//
// tests/data/console-answers/*.txt hold the rows: function, arguments, the console's return value and output bytes, and
// where they come from. known-differences.txt lists the rows we answer differently today, each with its gap and reason.
// The test fails on a difference that is not listed, and on a listed one that is gone: then its line is to be removed.
// The format is described in tests/data/console-answers/README.md. KYTY_CONSOLE_ANSWERS_EXTRA and
// KYTY_CONSOLE_ANSWERS_EXTRA_KNOWN name one more file of rows and of known differences; unset, there is none.
//
// Every group of rows runs in a child process with a time limit. A call that ends the emulator or never returns is that
// row's answer; the group is then run again without it, so the rows behind it are still compared.
#include "common/abi.h"
#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "kernel/fileSystem.h"
#include "kernel/memory.h"
#include "kernel/pthread.h"
#include "libs/controller.h"
#include "libs/libs.h"
#include "libs/network.h"
#include "loader/symbolDatabase.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr auto kGroupTimeLimit = std::chrono::seconds(10);

// Behind every buffer a call gets: a write there is a difference too, and does not hit anything else.
constexpr size_t  kGuardSize = 256;
constexpr uint8_t kGuardByte = 0xee;

// A file an environment variable names; empty if there is none.
std::string ExtraFile(const char* variable) {
	const char* path = std::getenv(variable);
	return path == nullptr ? std::string() : std::string(path);
}

// ---- The rows ----

struct Argument {
	enum class Kind { Value, Input, Output, Commands, Slot, SlotValue, User, Callback };

	Kind                 kind  = Kind::Value;
	uint64_t             value = 0; // Value. Slot: its size. SlotValue: added to it
	std::vector<uint8_t> bytes; // Input: what it holds. Output, Commands: what it (its memory) holds before the call.
	std::string          slot;

	[[nodiscard]] bool IsWritten() const { return kind == Kind::Output || kind == Kind::Commands; }
};

// An address that is only known during the call: where the buffer of an argument is, plus something.
struct BufferAddress {
	size_t   argument = 0;
	uint64_t offset   = 0;
};

struct Expected {
	bool                              any = false;
	std::optional<BufferAddress>      address; // the output holds this address
	std::vector<std::optional<uint8_t>> bytes; // nullopt: not compared. Bytes behind these must be left as they were.
};

struct Row {
	std::string              id;
	std::string              nid; // "-" for a helper of the test itself
	std::string              name;
	std::vector<Argument>    arguments;
	bool                     return_any  = false;
	bool                     return_wide = false; // compare 64 bits, not 32
	uint64_t                 return_value = 0;
	std::optional<BufferAddress> return_address; // instead of return_value
	std::string              save_return; // the slot that keeps the return value
	std::map<size_t, Expected> outputs;
	std::string              where; // file:line
};

struct Group {
	std::string                                      name;
	std::vector<std::pair<std::string, std::string>> environment;
	std::vector<Row>                                 rows;
};

struct Known {
	std::string gap;
	std::string reason;
	std::string where;
};

std::string Trim(const std::string& text) {
	const auto first = text.find_first_not_of(" \t\r");
	return first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

std::vector<std::string> SplitFields(const std::string& line) {
	std::vector<std::string> fields;
	std::string              field;
	bool                     quoted = false;
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) {
			quoted = !quoted;
		}
		if (line[i] == '|' && !quoted) {
			fields.push_back(Trim(field));
			field.clear();
		} else {
			field += line[i];
		}
	}
	fields.push_back(Trim(field));
	return fields;
}

std::vector<std::string> SplitWords(const std::string& text) {
	std::vector<std::string> words;
	std::string              word;
	bool                     quoted = false;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '"' && (i == 0 || text[i - 1] != '\\')) {
			quoted = !quoted;
		}
		if (text[i] == ' ' && !quoted) {
			if (!word.empty()) {
				words.push_back(word);
				word.clear();
			}
		} else {
			word += text[i];
		}
	}
	if (!word.empty()) {
		words.push_back(word);
	}
	return words;
}

class Reader {
public:
	std::vector<Group>           groups;
	std::map<std::string, Known> known;
	std::vector<std::string>     errors;

	void ReadRows(const std::string& file) {
		ForEachLine(file, [&](const std::string& line) {
			if (line.starts_with("group ")) {
				StartGroup(line);
			} else if (line.starts_with("again ")) {
				RepeatGroup(line);
			} else {
				ReadRow(line);
			}
		});
	}

	void ReadKnown(const std::string& file) {
		ForEachLine(file, [&](const std::string& line) {
			const auto fields = SplitFields(line);
			if (fields.size() != 3 || fields[0].empty() || fields[1].empty() || fields[2].empty()) {
				Error("a known difference is: row | gap | reason");
			} else if (!known.emplace(fields[0], Known {fields[1], fields[2], m_where}).second) {
				Error("listed twice: " + fields[0]);
			}
		});
	}

private:
	std::string           m_where;
	std::set<std::string> m_ids;

	void Error(const std::string& text) { errors.push_back(m_where + ": " + text); }

	template <typename F>
	void ForEachLine(const std::string& file, F&& f) {
		std::ifstream in(std::filesystem::path(KYTY_CONSOLE_ANSWERS) / file); // an absolute path stays as it is
		m_where = file;
		if (!in) {
			Error("cannot be read");
			return;
		}
		std::string line;
		for (int number = 1; std::getline(in, line); number++) {
			m_where = file + ":" + std::to_string(number);
			line    = Trim(line);
			if (!line.empty() && line[0] != '#') {
				f(line);
			}
		}
	}

	void StartGroup(const std::string& line) {
		const auto words = SplitWords(line);
		Group      group;
		group.name = words.size() > 1 ? words[1] : "";
		if (ReadSettings(words, 2, &group)) {
			groups.push_back(std::move(group));
		}
	}

	bool ReadSettings(const std::vector<std::string>& words, size_t first, Group* group) {
		for (size_t i = first; i < words.size(); i++) {
			const auto equals = words[i].find('=');
			if (equals == std::string::npos) {
				Error("a group's settings are NAME=value");
				return false;
			}
			group->environment.emplace_back(words[i].substr(0, equals), words[i].substr(equals + 1));
		}
		return true;
	}

	// The rows of a group once more, with more settings; their ids get the name behind them.
	void RepeatGroup(const std::string& line) {
		const auto words = SplitWords(line);
		const auto from  = std::find_if(groups.begin(), groups.end(), [&](const Group& group) { return words.size() > 3 && group.name == words[1]; });
		if (from == groups.end()) {
			Error("again is followed by the name of a group above, a name for this turn and NAME=value");
			return;
		}
		Group group = *from;
		group.name += "/" + words[2];
		if (!ReadSettings(words, 3, &group)) {
			return;
		}
		for (auto& row: group.rows) {
			row.id += "/" + words[2];
			if (!m_ids.insert(row.id).second) {
				Error("the id is used twice: " + row.id);
			}
		}
		groups.push_back(std::move(group));
	}

	bool ReadNumber(const std::string& text, uint64_t* value) {
		const bool  negative = text.starts_with("-");
		const auto* begin    = text.c_str() + (negative ? 1 : 0);
		char*       end      = nullptr;
		errno                = 0;
		const auto number    = std::strtoull(begin, &end, 0);
		if (*begin < '0' || *begin > '9' || *end != '\0' || errno != 0) {
			return false;
		}
		*value = negative ? ~number + 1 : number;
		return true;
	}

	// arg<number> or arg<number>+<offset>, an argument with a buffer
	std::optional<BufferAddress> ReadAddress(const std::string& text, const std::vector<Argument>& arguments) {
		const auto    plus = text.find('+');
		uint64_t      index = 0;
		BufferAddress address;
		if (!text.starts_with("arg") || !ReadNumber(text.substr(3, plus == std::string::npos ? plus : plus - 3), &index) ||
		    index >= arguments.size() || arguments[index].bytes.empty() ||
		    (plus != std::string::npos && !ReadNumber(text.substr(plus + 1), &address.offset))) {
			return std::nullopt;
		}
		address.argument = index;
		return address;
	}

	static int HexDigit(char c) {
		return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
	}

	// "text" with \" \\ and \xNN; the closing zero is part of it.
	bool ReadText(const std::string& text, std::vector<uint8_t>* bytes) {
		if (text.size() < 2 || text.front() != '"' || text.back() != '"') {
			return false;
		}
		for (size_t i = 1; i + 1 < text.size(); i++) {
			if (text[i] != '\\') {
				bytes->push_back(static_cast<uint8_t>(text[i]));
			} else if (text[i + 1] == 'x' && i + 4 < text.size() && HexDigit(text[i + 2]) >= 0 && HexDigit(text[i + 3]) >= 0) {
				bytes->push_back(static_cast<uint8_t>(HexDigit(text[i + 2]) * 16 + HexDigit(text[i + 3])));
				i += 3;
			} else {
				bytes->push_back(static_cast<uint8_t>(text[++i]));
			}
		}
		bytes->push_back(0);
		return true;
	}

	bool ReadPattern(const std::string& text, std::vector<std::optional<uint8_t>>* bytes) {
		if (text.empty() || text.size() % 2 != 0) {
			return false;
		}
		for (size_t i = 0; i < text.size(); i += 2) {
			if (text[i] == '.' && text[i + 1] == '.') {
				bytes->push_back(std::nullopt);
				continue;
			}
			const int high = HexDigit(text[i]);
			const int low  = HexDigit(text[i + 1]);
			if (high < 0 || low < 0) {
				return false;
			}
			bytes->push_back(static_cast<uint8_t>(high * 16 + low));
		}
		return true;
	}

	bool ReadBytes(const std::string& text, std::vector<uint8_t>* bytes) {
		std::vector<std::optional<uint8_t>> pattern;
		if (!ReadPattern(text, &pattern)) {
			return false;
		}
		for (const auto& byte: pattern) {
			if (!byte.has_value()) {
				return false;
			}
			bytes->push_back(*byte);
		}
		return true;
	}

	// date:2026-10-12T12:34:56.789012, the library's date record: six 16-bit fields and the microseconds
	static bool ReadDate(const std::string& text, std::vector<uint8_t>* bytes) {
		unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, micros = 0;
		int      used = 0;
		if (std::sscanf(text.c_str(), "%u-%u-%uT%u:%u:%u.%u%n", &year, &month, &day, &hour, &minute, &second, &micros, &used) != 7 ||
		    static_cast<size_t>(used) != text.size()) {
			return false;
		}
		for (const unsigned field: {year, month, day, hour, minute, second}) {
			bytes->push_back(static_cast<uint8_t>(field));
			bytes->push_back(static_cast<uint8_t>(field >> 8u));
		}
		for (int i = 0; i < 4; i++) {
			bytes->push_back(static_cast<uint8_t>(micros >> (8 * i)));
		}
		return true;
	}

	bool ReadArgument(const std::string& word, Argument* argument) {
		using Kind = Argument::Kind;
		if (word == "null") {
			return true;
		}
		if (word == "user" || word == "callback") {
			argument->kind = word == "user" ? Kind::User : Kind::Callback;
			return true;
		}
		if (word[0] == '&' || word[0] == '$') {
			// &name or &name:<size>, $name or $name+<offset>
			const bool address = word[0] == '&';
			const auto extra   = word.find(address ? ':' : '+');
			argument->kind     = address ? Kind::Slot : Kind::SlotValue;
			argument->slot     = word.substr(1, extra == std::string::npos ? extra : extra - 1);
			argument->value    = address ? sizeof(uint64_t) : 0;
			if (extra != std::string::npos && !ReadNumber(word.substr(extra + 1), &argument->value)) {
				return false;
			}
			return !argument->slot.empty() && (!address || (argument->value >= sizeof(uint64_t) && argument->value <= 65536));
		}
		if (word[0] == '"') {
			argument->kind = Kind::Input;
			return ReadText(word, &argument->bytes);
		}
		const auto colon = word.find(':');
		const auto kind  = word.substr(0, colon == std::string::npos ? 0 : colon);
		const auto rest  = colon == std::string::npos ? std::string() : word.substr(colon + 1);
		if (kind == "in" || kind == "inout") {
			argument->kind = kind == "in" ? Kind::Input : Kind::Output;
			return ReadBytes(rest, &argument->bytes);
		}
		if (kind == "date") {
			argument->kind = Kind::Input;
			return ReadDate(rest, &argument->bytes);
		}
		if (kind == "u64") {
			uint64_t value = 0;
			if (!ReadNumber(rest, &value)) {
				return false;
			}
			argument->kind = Kind::Input;
			for (int i = 0; i < 8; i++) {
				argument->bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
			}
			return true;
		}
		if (kind == "out" || kind == "commands") { // out:<size> or out:<size>*<byte it is filled with>
			const auto           star = rest.find('*');
			uint64_t             size = 0;
			std::vector<uint8_t> fill {0xcc};
			if (star != std::string::npos) {
				fill.clear();
				if (!ReadBytes(rest.substr(star + 1), &fill) || fill.size() != 1) {
					return false;
				}
			}
			if (!ReadNumber(rest.substr(0, star), &size) || size == 0 || size > 65536) {
				return false;
			}
			argument->kind = kind == "out" ? Kind::Output : Kind::Commands;
			argument->bytes.assign(size, fill[0]);
			return true;
		}
		return ReadNumber(word, &argument->value);
	}

	void ReadRow(const std::string& line) {
		const auto fields = SplitFields(line);
		if (fields.size() < 5 || groups.empty()) {
			Error("a row is: id | NID name | arguments | return | outputs | source, inside a group");
			return;
		}
		Row row;
		row.id    = fields[0];
		row.where = m_where;
		if (row.id.empty() || !m_ids.insert(row.id).second) {
			Error("the id is empty or used twice: " + row.id);
		}
		const auto function = SplitWords(fields[1]);
		if (function.size() != 2) {
			Error("the function is: NID name");
			return;
		}
		row.nid  = function[0];
		row.name = function[1];
		for (const auto& word: SplitWords(fields[2])) {
			Argument argument;
			if (!ReadArgument(word, &argument)) {
				Error("not an argument: " + word);
				return;
			}
			row.arguments.push_back(std::move(argument));
		}
		if (row.arguments.size() > 6) {
			Error("more than six arguments");
		}

		const auto result = SplitWords(fields[3]);
		if (result.empty() || (result.size() != 1 && (result.size() != 3 || result[1] != "->"))) {
			Error("the return is: value, or value -> slot");
			return;
		}
		auto value = result[0];
		if (result.size() == 3) {
			row.save_return = result[2];
		}
		if (value.starts_with("u64:")) {
			row.return_wide = true;
			value           = value.substr(4);
		}
		row.return_any     = value == "any";
		row.return_address = ReadAddress(value, row.arguments);
		if (!row.return_any && !row.return_address.has_value() && !ReadNumber(value, &row.return_value)) {
			Error("not a return value: " + value);
		}

		for (const auto& word: SplitWords(fields[4])) {
			const auto equals = word.find('=');
			uint64_t   index  = 0;
			Expected   expected;
			if (equals == std::string::npos || !ReadNumber(word.substr(0, equals), &index) || index >= row.arguments.size() ||
			    !row.arguments[index].IsWritten()) {
				Error("not an output argument: " + word);
				continue;
			}
			const auto text = word.substr(equals + 1);
			if (text == "any") {
				expected.any = true;
			} else if ((expected.address = ReadAddress(text, row.arguments)).has_value()) {
				if (row.arguments[index].bytes.size() != sizeof(uint64_t)) {
					Error("an address needs an output of 8 bytes: " + word);
				}
			} else if (text[0] == '"') {
				std::vector<uint8_t> bytes;
				if (!ReadText(text, &bytes)) {
					Error("not a text: " + text);
				}
				expected.bytes.assign(bytes.begin(), bytes.end());
			} else if (text != "kept" && !ReadPattern(text, &expected.bytes)) {
				Error("not bytes: " + text);
			}
			if (expected.bytes.size() > row.arguments[index].bytes.size()) {
				Error("more bytes expected than the output has: " + word);
			}
			row.outputs[index] = std::move(expected);
		}
		for (size_t i = 0; i < row.arguments.size(); i++) {
			if (row.arguments[i].IsWritten() && !row.outputs.contains(i)) {
				Error("argument " + std::to_string(i) + " is an output without an expected value");
			}
		}
		groups.back().rows.push_back(std::move(row));
	}
};

// ---- The child: calls the rows of one group ----

int g_callback_calls = 0;

void KYTY_SYSV_ABI CountCallback(int, void*) {
	g_callback_calls++;
}

std::string Hex(uint64_t value) {
	char text[32];
	std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
	return text;
}

std::string Hex(const std::vector<uint8_t>& bytes) {
	std::string text;
	for (const auto byte: bytes) {
		char digits[4];
		std::snprintf(digits, sizeof(digits), "%02x", byte);
		text += digits;
	}
	return text;
}

// The library's command buffer object (libs/agc.cpp has it as Gen5::CommandBuffer), without a function to get more room.
struct CommandBufferObject {
	uint8_t* bottom;
	uint8_t* top;
	uint8_t* cursor_up;
	uint8_t* cursor_down;
	void*    callback;
	void*    user_data;
	uint32_t reserved_dw;
};

class Child {
public:
	explicit Child(int out): m_out(out) {}

	void Run(const Group& group, const std::set<std::string>& skip) {
		for (const auto& [name, value]: group.environment) {
			setenv(name.c_str(), value.c_str(), 1);
		}
		StartLibraries();
		Say("ready\n");
		for (const auto& row: group.rows) {
			if (skip.contains(row.id)) {
				continue;
			}
			Say("call\t" + row.id + "\n");
			const auto difference = Compare(row);
			Say("answer\t" + row.id + "\t" + difference + "\n");
		}
		Say("end\n");
	}

private:
	int                                         m_out;
	Loader::SymbolDatabase                      m_symbols;
	std::map<std::string, std::vector<uint8_t>> m_slots; // sized at the first use and never again: calls keep the address

	void Say(const std::string& text) const {
		size_t done = 0;
		while (done < text.size()) {
			const auto written = write(m_out, text.data() + done, text.size() - done);
			if (written <= 0) {
				_exit(3);
			}
			done += static_cast<size_t>(written);
		}
	}

	void StartLibraries() {
		Common::InitializeThreads();
		static Common::Subsystems subsystems;
		subsystems.Initialize<Config::Lifecycle>();
		Config::ConfigOptions options;
		options.printf_direction = Config::LogDirection::Silent;
		Config::Load(options);
		subsystems.Initialize<Log::Lifecycle>();
		subsystems.Initialize<Libs::LibKernel::PthreadLifecycle>();
		subsystems.Initialize<Libs::Network::Lifecycle>();
		subsystems.Initialize<Libs::LibKernel::Memory::Lifecycle>();
		subsystems.Initialize<Libs::LibKernel::FileSystem::Lifecycle>();
		subsystems.Initialize<Libs::Controller::Lifecycle>();
		Libs::LibKernel::PthreadInitSelfForMainThread();
		Libs::InitAll(&m_symbols);
	}

	std::vector<uint8_t>& Slot(const std::string& name, size_t size) {
		auto& slot = m_slots[name];
		if (slot.empty()) {
			slot.assign(size, 0);
		}
		return slot;
	}

	// Empty: as the console. Otherwise what is different.
	std::string Compare(const Row& row) {
		std::vector<std::vector<uint8_t>> buffers(row.arguments.size());
		std::vector<CommandBufferObject>  objects(row.arguments.size());
		uint64_t                          a[6] {};
		for (size_t i = 0; i < row.arguments.size(); i++) {
			const auto& argument = row.arguments[i];
			switch (argument.kind) {
				case Argument::Kind::Value: a[i] = argument.value; break;
				case Argument::Kind::Input:
				case Argument::Kind::Output:
				case Argument::Kind::Commands: {
					buffers[i] = argument.bytes;
					buffers[i].resize(argument.bytes.size() + kGuardSize, kGuardByte);
					auto* begin = buffers[i].data();
					auto* end   = begin + argument.bytes.size();
					objects[i]  = {begin, end, begin, end, nullptr, nullptr, 0};
					a[i]        = argument.kind == Argument::Kind::Commands ? reinterpret_cast<uint64_t>(&objects[i])
					                                                        : reinterpret_cast<uint64_t>(begin);
					break;
				}
				case Argument::Kind::Slot: {
					auto& slot = Slot(argument.slot, argument.value);
					if (slot.size() < argument.value) {
						return "not called: &" + argument.slot + " was smaller at its first use";
					}
					a[i] = reinterpret_cast<uint64_t>(slot.data());
					break;
				}
				case Argument::Kind::SlotValue:
					if (!m_slots.contains(argument.slot)) {
						return "not called: no row before it filled $" + argument.slot;
					}
					std::memcpy(&a[i], m_slots[argument.slot].data(), sizeof(a[i]));
					a[i] += argument.value;
					break;
				case Argument::Kind::User: a[i] = static_cast<uint64_t>(Config::GetUserId()); break;
				case Argument::Kind::Callback: a[i] = reinterpret_cast<uint64_t>(&CountCallback); break;
			}
		}

		uint64_t returned = 0;
		if (row.nid == "-") {
			if (!Helper(row.name, a, &returned)) {
				return "not called: the test has no helper of that name";
			}
		} else {
			const auto* symbol = m_symbols.FindByNid(row.nid, Loader::SymbolType::Func);
			if (symbol == nullptr) {
				return "not registered: a title gets 0 and no output";
			}
			using Function = uint64_t(KYTY_SYSV_ABI*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
			returned       = reinterpret_cast<Function>(symbol->vaddr)(a[0], a[1], a[2], a[3], a[4], a[5]);
		}
		if (!row.save_return.empty()) {
			std::memcpy(Slot(row.save_return, sizeof(returned)).data(), &returned, sizeof(returned));
		}

		std::string difference;
		const auto  mask = row.return_wide ? ~uint64_t {0} : uint64_t {0xffffffff};
		if (row.return_address.has_value()) {
			difference = CompareAddress(returned, *row.return_address, buffers);
			if (!difference.empty()) {
				difference = "returns " + difference;
			}
		} else if (!row.return_any && (returned & mask) != (row.return_value & mask)) {
			difference = "returns " + Hex(returned & mask) + ", the console " + Hex(row.return_value & mask);
		}
		const auto differs = [&difference](size_t index, const std::string& text) {
			difference += (difference.empty() ? "argument " : "; argument ") + std::to_string(index) + " " + text;
		};
		for (size_t i = 0; i < row.arguments.size(); i++) {
			const auto size = row.arguments[i].bytes.size();
			if (std::any_of(buffers[i].begin() + static_cast<ptrdiff_t>(size), buffers[i].end(),
			                [](uint8_t byte) { return byte != kGuardByte; })) {
				differs(i, "is written behind its " + std::to_string(size) + " bytes");
			}
		}
		for (const auto& [index, expected]: row.outputs) {
			if (expected.any) {
				continue;
			}
			const auto& before = row.arguments[index].bytes;
			const auto& after  = buffers[index];
			if (expected.address.has_value()) {
				uint64_t value = 0;
				std::memcpy(&value, after.data(), sizeof(value));
				const auto text = CompareAddress(value, *expected.address, buffers);
				if (!text.empty()) {
					differs(index, "has " + text);
				}
				continue;
			}
			if (row.arguments[index].kind == Argument::Kind::Commands) {
				const auto used = objects[index].cursor_up - objects[index].bottom;
				if (used != static_cast<ptrdiff_t>(expected.bytes.size())) {
					differs(index, "has " + std::to_string(used) + " bytes of commands, the console " +
					                   std::to_string(expected.bytes.size()));
				}
			}
			for (size_t i = 0; i < before.size(); i++) {
				const bool listed = i < expected.bytes.size();
				if (listed && !expected.bytes[i].has_value()) {
					continue;
				}
				const auto wanted = listed ? *expected.bytes[i] : before[i];
				if (after[i] != wanted) {
					const auto begin = after.begin() + static_cast<ptrdiff_t>(i);
					const auto count = static_cast<ptrdiff_t>(std::min<size_t>(before.size() - i, 16));
					differs(index, "has " + Hex(std::vector<uint8_t>(begin, begin + count)) + " from byte " + std::to_string(i) +
					                   ", the console " + Hex(std::vector<uint8_t> {wanted}) + " there");
					break;
				}
			}
		}
		return difference;
	}

	// Empty: it is that address. Otherwise what it is and what it should be.
	static std::string CompareAddress(uint64_t value, const BufferAddress& address, const std::vector<std::vector<uint8_t>>& buffers) {
		const auto begin = reinterpret_cast<uint64_t>(buffers[address.argument].data());
		if (value == begin + address.offset) {
			return {};
		}
		const auto name = "arg" + std::to_string(address.argument) + "+";
		return (value - begin <= buffers[address.argument].size() ? name + std::to_string(value - begin) : Hex(value)) +
		       ", the console " + name + std::to_string(address.offset);
	}

	static bool Helper(const std::string& name, const uint64_t* a, uint64_t* returned) {
		if (name == "read32") {
			std::memcpy(returned, reinterpret_cast<const void*>(a[0]), sizeof(uint32_t));
		} else if (name == "write32") {
			const auto value = static_cast<uint32_t>(a[1]);
			std::memcpy(reinterpret_cast<void*>(a[0]), &value, sizeof(value));
		} else if (name == "copy") { // out, from, size
			std::memcpy(reinterpret_cast<void*>(a[0]), reinterpret_cast<const void*>(a[1]), a[2]);
		} else if (name == "callback-calls") { // since it was last asked
			*returned        = static_cast<uint64_t>(g_callback_calls);
			g_callback_calls = 0;
		} else {
			return false;
		}
		return true;
	}
};

// ---- The parent ----

struct Outcome {
	std::map<std::string, std::string> differences; // by row; empty text: as the console
	std::string                        failure;     // the group could not be run at all
};

// The line behind the emulator's "--- Fatal Error ---", if it printed one.
std::string FatalReason(FILE* printed) {
	std::rewind(printed);
	char line[1024];
	bool fatal = false;
	while (std::fgets(line, sizeof(line), printed) != nullptr) {
		const auto text = Trim(std::string(line).substr(0, std::strcspn(line, "\n")));
		if (fatal && !text.empty()) {
			return " (" + text + ")";
		}
		fatal = fatal || text == "--- Fatal Error ---";
	}
	return {};
}

// One child. `last` is the row it was calling when it ended or was stopped, empty if it came to its end.
void RunChild(const Group& group, const std::set<std::string>& skip, Outcome* outcome, std::string* last, std::string* how) {
	int fds[2];
	if (pipe(fds) != 0) {
		outcome->failure = "no pipe";
		return;
	}
	FILE* printed = std::tmpfile();
	std::fflush(nullptr);
	const pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		outcome->failure = "no child process";
		return;
	}
	if (pid == 0) {
		close(fds[0]);
		if (printed != nullptr) {
			dup2(fileno(printed), STDOUT_FILENO);
			dup2(fileno(printed), STDERR_FILENO);
		}
		Child(fds[1]).Run(group, skip);
		_exit(0); // no shutdown: threads of the libraries may still run
	}
	close(fds[1]);

	const auto  deadline = std::chrono::steady_clock::now() + kGroupTimeLimit;
	std::string text;
	bool        stopped = false;
	for (;;) {
		const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
		pollfd     wait {.fd = fds[0], .events = POLLIN, .revents = 0};
		const int  ready = left.count() > 0 ? poll(&wait, 1, static_cast<int>(left.count())) : 0;
		if (ready < 0 && errno == EINTR) {
			continue;
		}
		if (ready <= 0) {
			stopped = true;
			kill(pid, SIGKILL);
			break;
		}
		char       buffer[4096];
		const auto size = read(fds[0], buffer, sizeof(buffer));
		if (size <= 0) {
			break;
		}
		text.append(buffer, static_cast<size_t>(size));
	}
	close(fds[0]);
	int status = 0;
	waitpid(pid, &status, 0);

	bool               ready = false;
	bool               ended = false;
	std::istringstream lines(text);
	std::string        line;
	while (std::getline(lines, line)) {
		if (line == "ready") {
			ready = true;
		} else if (line == "end") {
			ended = true;
		} else if (line.starts_with("call\t")) {
			*last = line.substr(5);
		} else if (line.starts_with("answer\t")) {
			const auto tab                           = line.find('\t', 7);
			outcome->differences[line.substr(7, tab - 7)] = line.substr(tab + 1);
			last->clear();
		}
	}
	*how = stopped               ? "does not return"
	       : WIFSIGNALED(status) ? std::string("ends the emulator: ") + strsignal(WTERMSIG(status))
	                             : "ends the emulator: exit code " + std::to_string(WEXITSTATUS(status));
	if (printed != nullptr) {
		*how += FatalReason(printed);
		std::fclose(printed);
	}
	if (!ready || (!ended && last->empty())) {
		outcome->failure = "the group's libraries did not start or the child ended between two rows: " + *how;
	}
}

Outcome RunGroup(const Group& group) {
	Outcome               outcome;
	std::set<std::string> skip;
	while (outcome.failure.empty()) {
		std::string last;
		std::string how;
		RunChild(group, skip, &outcome, &last, &how);
		if (last.empty()) {
			break;
		}
		outcome.differences[last] = how;
		skip.insert(last); // each pass takes one row out, so this ends
	}
	return outcome;
}

TEST(ConsoleAnswers, OursAreTheConsoles) {
	Reader reader;
	reader.ReadRows("obscene.txt");
	reader.ReadRows("single-values.txt");
	reader.ReadRows("ps5-pro-probe.txt");
	reader.ReadRows("with-switches.txt");
	reader.ReadKnown("known-differences.txt");
	if (const auto extra = ExtraFile("KYTY_CONSOLE_ANSWERS_EXTRA"); !extra.empty()) {
		reader.ReadRows(extra);
	}
	if (const auto extra = ExtraFile("KYTY_CONSOLE_ANSWERS_EXTRA_KNOWN"); !extra.empty()) {
		reader.ReadKnown(extra);
	}
	for (const auto& error: reader.errors) {
		ADD_FAILURE() << error;
	}
	ASSERT_TRUE(reader.errors.empty());

	std::set<std::string> ids;
	size_t                rows = 0;
	size_t                same = 0;
	size_t                listed = 0;
	for (const auto& group: reader.groups) {
		const auto outcome = RunGroup(group);
		EXPECT_EQ(outcome.failure, "") << "group " << group.name;
		size_t group_same   = 0;
		size_t group_listed = 0;
		for (const auto& row: group.rows) {
			ids.insert(row.id);
			const auto answer = outcome.differences.find(row.id);
			if (answer == outcome.differences.end()) {
				ADD_FAILURE() << row.where << ": " << row.id << " was not called";
				continue;
			}
			const auto known = reader.known.find(row.id);
			if (answer->second.empty()) {
				group_same++;
				if (known != reader.known.end()) {
					ADD_FAILURE() << row.id << " now answers as the console: remove " << known->second.where << " ("
					              << known->second.gap << ")";
				}
			} else if (known == reader.known.end()) {
				ADD_FAILURE() << row.where << ": " << row.id << " (" << row.name << "): " << answer->second;
			} else {
				group_listed++;
				std::printf("  known, %s: %s (%s): %s\n", known->second.gap.c_str(), row.id.c_str(), row.name.c_str(),
				            answer->second.c_str());
			}
		}
		std::printf("%-20s %3zu rows, %3zu as the console, %2zu known differences\n", group.name.c_str(), group.rows.size(),
		            group_same, group_listed);
		rows += group.rows.size();
		same += group_same;
		listed += group_listed;
	}
	for (const auto& [id, known]: reader.known) {
		EXPECT_TRUE(ids.contains(id)) << known.where << ": there is no row " << id;
	}
	std::printf("%zu rows, %zu as the console, %zu known differences\n", rows, same, listed);
}

} // namespace

int main(int argc, char** argv) {
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
