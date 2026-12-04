/*
Usage: 
  char value[FILE_NAME_LEN]; // Caller must ensure buffer is at least FILE_NAME_LEN bytes.
  String json = http.getString();
  getJsonValue(json.c_str(), "find", value, nullptr, 1); // 'value' contains the returned string.
  // s60sc 2026
*/

#include "appGlobals.h"

struct Slice {
    const char* ptr;
    size_t len;
};

struct SearchContext {
    const char* key;
    size_t keyLen;
    int targetOccurrence;
    bool extractNested;
    const char* nestedKey;
    size_t nestedKeyLen;
};

static inline __attribute__((always_inline)) bool isJsonWhitespace(char c) noexcept {
    const auto uc = static_cast<unsigned char>(c);
    if (uc > 0x20) return false;
    return uc == ' ' || uc == '\t' || uc == '\n' || uc == '\r';
}

static inline __attribute__((always_inline)) bool isDelimiterOrWhitespace(char c) noexcept {
    const auto uc = static_cast<unsigned char>(c);
    if (uc <= 0x20) return true; // whitespace and control characters
    return uc == ',' || uc == '}' || uc == ']';
}

static inline void skipWhitespace(const char*& p, const char* end) {
    while (p < end && isJsonWhitespace(*p)) p++;
}

static Slice parseString(const char*& p, const char* end) {
    if (p >= end || *p != '"') return {nullptr, 0};
    p++; // skip opening quote
    const char* start = p;
    while (p < end) {
        char c = *p;
        if (c == '\\' && (p + 1) < end) {
            p += 2; // skip escaped character safely
        } else if (c == '"') {
            size_t len = p - start;
            p++; // skip closing quote
            return {start, len};
        } else {
            p++;
        }
    }
    return {nullptr, 0};
}

static void skipValue(const char*& p, const char* end) {
    if (p >= end) return;
    char c = *p;
    if (c == '"') {
        (void)parseString(p, end);
        return;
    }

    if (c == '{') {
        int depth = 1;
        p++;
        while (p < end) {
            char ch = *p;
            if (ch == '"') {
                (void)parseString(p, end);
            } else if (ch == '{') {
                depth++; p++;
            } else if (ch == '}') {
                depth--; p++;
            } else {
                p++;
            }
        }
        return;
    }

    if (c == '[') {
        int depth = 1;
        p++;
        while (p < end) {
            char ch = *p;
            if (ch == '"') {
                (void)parseString(p, end);
            } else if (ch == '[') {
                depth++; p++;
            } else if (ch == ']') {
                depth--; p++;
            } else {
                p++;
            }
        }
        return;
    }
    // Skip number, boolean, or null
    while (p < end && !isDelimiterOrWhitespace(*p)) p++;
}

static Slice parseValue(const char*& p, const char* end) {
    if (p >= end) return {nullptr, 0};
    const char* start = p;
    char c = *p;
    if (c == '"') return parseString(p, end);

    if (c == '{' || c == '[') {
        skipValue(p, end);
        return {start, size_t(p - start)};
    }
    // Skip number, boolean, or null
    while (p < end && !isDelimiterOrWhitespace(*p)) p++;

    // Trim trailing whitespace
    const char* finish = p;
    while (finish > start && isJsonWhitespace(*(finish - 1))) finish--;
    
    return {start, size_t(finish - start)};
}

static Slice findNthOccurrence(const char*& p, const char* end, const SearchContext& ctx, int& occurrence, int depth);

static Slice extractNestedValue(const char* obj, size_t len, const char* nestedKey, size_t nestedKeyLen) {
    const char* p = obj;
    const char* end = obj + len;
    int count = 0;
    SearchContext ctx = {nestedKey, nestedKeyLen, 1, false, nullptr, 0};
    return findNthOccurrence(p, end, ctx, count, 0);
}

static Slice findNthOccurrence(const char*& p, const char* end, const SearchContext& ctx, int& occurrence, int depth) {
    // Prevent stack overflow on deeply nested or malformed JSON (max 16 levels)
    if (depth > 16) return {nullptr, 0};

    skipWhitespace(p, end);
    if (p >= end) return {nullptr, 0};

    char c = *p;
    if (c == '{') {
        p++;
        while (p < end) {
            skipWhitespace(p, end);
            if (p >= end) break;
            char ch = *p;
            if (ch == '}') { p++; break; }

            Slice k = parseString(p, end);
            skipWhitespace(p, end);
            if (p >= end || *p != ':') return {nullptr, 0};
            p++;
            skipWhitespace(p, end);

            bool match = (k.len == ctx.keyLen && memcmp(k.ptr, ctx.key, ctx.keyLen) == 0);
            if (match) {
                occurrence++;
                if (occurrence == ctx.targetOccurrence) {
                    Slice v = parseValue(p, end);
                    if (ctx.extractNested && v.ptr && v.len && *v.ptr == '{') {
                        return extractNestedValue(v.ptr, v.len, ctx.nestedKey, ctx.nestedKeyLen);
                    }
                    return v;
                } else {
                    skipValue(p, end);
                }
            } else {
                char nextC = *p;
                if (nextC == '{' || nextC == '[') {
                    Slice r = findNthOccurrence(p, end, ctx, occurrence, depth + 1);
                    if (r.ptr) return r;
                } else {
                    skipValue(p, end);
                }
            }

            skipWhitespace(p, end);
            if (p < end && *p == ',') p++;
        }
    } else if (c == '[') {
        p++;
        while (p < end) {
            skipWhitespace(p, end);
            if (p >= end) break;
            char ch = *p;
            if (ch == ']') { p++; break; }
            if (ch == '{' || ch == '[') {
                Slice r = findNthOccurrence(p, end, ctx, occurrence, depth + 1);
                if (r.ptr) return r;
            } else {
                skipValue(p, end);
            }
            skipWhitespace(p, end);
            if (p < end && *p == ',') p++;
        }
    }

    return {nullptr, 0};
}

bool getJsonValue(const char* json, const char* key, char* value, const char* nestedKey, int occurrence) {
    // Returns nth occurrence (1-indexed, default is 1).
    // If nestedKey is provided, extracts that field from the object value.
    if (!json || !key || !value) return false;

    size_t keyLen = strlen(key);
    if (keyLen == 0) return false; // Prevent matching empty keys

    const char* p = json;
    const char* end = json + strlen(json);
    size_t nestedKeyLen = nestedKey ? strlen(nestedKey) : 0;
    if (occurrence < 1) occurrence = 1;
    
    int count = 0;
    SearchContext ctx = {key, keyLen, occurrence, nestedKey && nestedKey[0], nestedKey, nestedKeyLen};
    Slice result = findNthOccurrence(p, end, ctx, count, 0);

    if (!result.ptr) {
        value[0] = '\0';
        return false;
    }

    // Safe truncation to prevent buffer overflow
    size_t len = (result.len < (FILE_NAME_LEN - 1)) ? result.len : (FILE_NAME_LEN - 1);
    memcpy(value, result.ptr, len);
    value[len] = '\0';
    return true;
}
