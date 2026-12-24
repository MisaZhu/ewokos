#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

// All pointers refer to this instance's storage. Parse into a spare model,
// then swap pointers only after validating the complete document.
struct UiModel {
	enum { MAX_BYTES = 65535, MAX_NODES = 128, MAX_SIGNALS = 16, MAX_DEPTH = 16 };
	struct Signal { const char* name; int value; } signals[MAX_SIGNALS];
	struct Node {
		char kind;
		int parent;
		const char* text;
		int target, delta;
	} nodes[MAX_NODES];
	const char* title;
	int count, signalCount;

	UiModel() = default;
	UiModel(const UiModel&) = delete;
	UiModel& operator=(const UiModel&) = delete;

	bool parse(const char* data, size_t size, const UiModel* old = nullptr) {
		if (!data || !size || size > MAX_BYTES || data[size-1] != '\n' || old == this)
			return false;
		for (size_t i = 0; i < size; ++i)
			if ((unsigned char)data[i] < 32 && data[i] != '\n' && data[i] != '\t')
				return false;
		memcpy(storage, data, size);
		storage[size] = 0;
		char* cursor = storage;
		char* line = take(cursor, '\n');
		char* header = take(line, '\t');
		if (strcmp(header, "NSH1") || !line || strchr(line, '\t') || strchr(line, '{') || strchr(line, '}') || strlen(line) > 31)
			return false;
		title = line;
		count = signalCount = 0;
		int parent = -1, depth = 0;
		while (cursor && *cursor) {
			line = take(cursor, '\n');
			if (!strcmp(line, "END"))
				return count && !depth && cursor && !*cursor;
			if (!strcmp(line, "E")) {
				if (!depth) return false;
				parent = nodes[parent].parent;
				--depth;
				continue;
			}
			char* type = take(line, '\t');
			if (!line || strlen(type) != 1) return false;
			char* text = take(line, '\t');
			if (*type == 'S') {
				if (count || signalCount == MAX_SIGNALS || !identifier(text) || lookup(text) >= 0)
					return false;
				Signal& s = signals[signalCount++];
				s.name = text;
				if (!integer(line, s.value)) return false;
				int i = old ? old->lookup(text) : -1;
				if (i >= 0) s.value = old->signals[i].value;
				continue;
			}
			if (count == MAX_NODES || (count && !depth)) return false;
			int index = count++;
			Node& n = nodes[index];
			n = {*type, parent, text, -1, 0};
			if (*type == 'V') {
				if (line || ++depth > MAX_DEPTH || (strcmp(text, "row") && strcmp(text, "column")))
					return false;
				parent = index;
			} else {
				if (*type == 'B' && line) {
					n.target = lookup(take(line, '\t'));
					if (n.target < 0 || !integer(line, n.delta)) return false;
				} else if (*type != 'T' || line) return false;
				char buffer[1024];
				if (strlen(text) > 255 || !render(index, buffer, sizeof buffer)) return false;
			}
		}
		return false;
	}

	bool press(int index) {
		if (index < 0 || index >= count || nodes[index].kind != 'B') return false;
		const Node& n = nodes[index];
		int& value = signals[n.target].value;
		int64_t next = (int64_t)value + n.delta;
		if (next < INT32_MIN || next > INT32_MAX) return false;
		value = (int)next;
		return true;
	}

	bool render(int index, char* out, size_t capacity) const {
		if (!out || !capacity || index < 0 || index >= count || nodes[index].kind == 'V')
			return false;
		const char* p = nodes[index].text;
		while (*p) {
			if (*p == '}' || capacity <= 1) return false;
			if (*p != '{') {
				*out++ = *p++;
				--capacity;
				continue;
			}
			const char* end = strchr(++p, '}');
			if (!end) return false;
			int i = lookup(p, end - p);
			if (i < 0) return false;
			char digits[16];
			int len = snprintf(digits, sizeof digits, "%d", signals[i].value);
			if (len <= 0 || (size_t)len >= capacity || (size_t)len >= sizeof digits) return false;
			memcpy(out, digits, len);
			out += len;
			capacity -= len;
			p = end + 1;
		}
		*out = 0;
		return true;
	}

private:
	char storage[MAX_BYTES + 1];
	static char* take(char*& cursor, char sep) {
		char* start = cursor;
		cursor = strchr(start, sep);
		if (cursor) *cursor++ = 0;
		return start;
	}
	static bool identifier(const char* s) {
		if (!*s) return false;
		for (const char* p = s; *p; ++p) {
			char c = *p;
			if (!(c == '_' || c == '$' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
					|| (p != s && c >= '0' && c <= '9'))) return false;
		}
		return true;
	}
	int lookup(const char* name, size_t size = (size_t)-1) const {
		if (size == (size_t)-1) size = strlen(name);
		for (int i = 0; i < signalCount; ++i)
			if (strlen(signals[i].name) == size && !memcmp(signals[i].name, name, size)) return i;
		return -1;
	}
	static bool integer(const char* p, int& value) {
		if (!p) return false;
		bool negative = *p == '-';
		if (negative) ++p;
		if (!*p) return false;
		int64_t n = 0;
		for (; *p; ++p) {
			if (*p < '0' || *p > '9') return false;
			n = n * 10 + (*p - '0');
			if (n > (negative ? -(int64_t)INT32_MIN : INT32_MAX)) return false;
		}
		value = (int)(negative ? -n : n);
		return true;
	}
};
