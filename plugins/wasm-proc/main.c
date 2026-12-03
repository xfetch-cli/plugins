/*
 * wasm-proc: xfetch WebAssembly plugin in freestanding C.
 *
 * Reads /proc through the sandboxed filesystem capability (the manifest
 * preopens /proc read-only) and reports load average, memory usage and
 * uptime. No wasi-libc is used: the only imports are the WASI preview 1
 * functions it actually calls.
 *
 * The plugin also answers admin describe requests with its manifest metadata;
 * the JSON scanner below is intentionally small because the guest has no libc.
 */

typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned char u8;

__attribute__((import_module("wasi_snapshot_preview1"), import_name("fd_read")))
extern u32 fd_read(u32 fd, const void *iovs, u32 iovs_len, u32 *nread);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("fd_write")))
extern u32 fd_write(u32 fd, const void *iovs, u32 iovs_len, u32 *nwritten);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("fd_close")))
extern u32 fd_close(u32 fd);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("path_open")))
extern u32 path_open(u32 fd, u32 dirflags, const u8 *path, u32 path_len, u32 oflags,
                     u64 rights_base, u64 rights_inheriting, u32 fdflags, u32 *opened_fd);

#define FD_READ_RIGHT 2ULL
#define PREOPEN_FD 3
#define REQUEST_MAX 16384
#define OUTPUT_MAX 16384
#define ADMIN_NAME_MAX 256
#define ADMIN_VERSION_MAX 64
#define ADMIN_DESCRIPTION_MAX 1024
#define REQUEST_KIND_MAX 64
#define REQUEST_OPERATION_MAX 32

typedef struct {
    u8 *buf;
    u32 len;
} iovec;

typedef struct {
    const u8 *data;
    u32 len;
    u32 pos;
} json_cursor;

static u8 filebuf[8192];
static u8 requestbuf[REQUEST_MAX];
static u8 output[OUTPUT_MAX];

static u8 admin_name[ADMIN_NAME_MAX];
static u32 admin_name_len;
static u8 admin_version[ADMIN_VERSION_MAX];
static u32 admin_version_len;
static u8 admin_description[ADMIN_DESCRIPTION_MAX];
static u32 admin_description_len;
static u8 request_kind[REQUEST_KIND_MAX];
static u32 request_kind_len;
static u8 request_operation[REQUEST_OPERATION_MAX];
static u32 request_operation_len;

/* Reads an allowlisted /proc file into filebuf, NUL terminated. */
static u32 read_proc(const char *name, u32 name_len) {
    u32 fd = 0;
    if (path_open(PREOPEN_FD, 0, (const u8 *)name, name_len, 0, FD_READ_RIGHT, 0, 0, &fd) != 0) {
        return 0;
    }
    iovec io = {filebuf, sizeof(filebuf) - 1};
    u32 nread = 0;
    if (fd_read(fd, &io, 1, &nread) != 0) {
        fd_close(fd);
        return 0;
    }
    fd_close(fd);
    filebuf[nread] = 0;
    return nread;
}

/* Reads the request from stdin into requestbuf, NUL terminated. */
static u32 read_stdin(void) {
    u32 total = 0;
    while (total < sizeof(requestbuf) - 1) {
        iovec io = {requestbuf + total, (u32)(sizeof(requestbuf) - 1 - total)};
        u32 nread = 0;
        if (fd_read(0, &io, 1, &nread) != 0 || nread == 0) {
            break;
        }
        total += nread;
    }
    requestbuf[total] = 0;
    return total;
}

static u32 append(u32 pos, const char *s) {
    while (*s) {
        output[pos++] = (u8)*s++;
    }
    return pos;
}

static u32 append_json_string(u32 pos, const u8 *s, u32 len) {
    output[pos++] = '"';
    for (u32 i = 0; i < len; i++) {
        u8 ch = s[i];
        switch (ch) {
            case '"':
                output[pos++] = '\\';
                output[pos++] = '"';
                break;
            case '\\':
                output[pos++] = '\\';
                output[pos++] = '\\';
                break;
            case '\b':
                output[pos++] = '\\';
                output[pos++] = 'b';
                break;
            case '\f':
                output[pos++] = '\\';
                output[pos++] = 'f';
                break;
            case '\n':
                output[pos++] = '\\';
                output[pos++] = 'n';
                break;
            case '\r':
                output[pos++] = '\\';
                output[pos++] = 'r';
                break;
            case '\t':
                output[pos++] = '\\';
                output[pos++] = 't';
                break;
            default:
                if (ch < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    output[pos++] = '\\';
                    output[pos++] = 'u';
                    output[pos++] = '0';
                    output[pos++] = '0';
                    output[pos++] = (u8)hex[(ch >> 4) & 0x0f];
                    output[pos++] = (u8)hex[ch & 0x0f];
                } else {
                    output[pos++] = ch;
                }
                break;
        }
    }
    output[pos++] = '"';
    return pos;
}

static u32 append_u32(u32 pos, u32 value) {
    char digits[10];
    u32 count = 0;
    if (value == 0) {
        digits[count++] = '0';
    }
    while (value > 0) {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    }
    while (count > 0) {
        output[pos++] = (u8)digits[--count];
    }
    return pos;
}

/* Appends a kibibyte count as GiB with one decimal (e.g. 31.2). */
static u32 append_gib(u32 pos, u32 kib) {
    u32 tenths = (kib * 10) / 1048576;
    pos = append_u32(pos, tenths / 10);
    output[pos++] = '.';
    output[pos++] = (u8)('0' + tenths % 10);
    return append(pos, " GiB");
}

static int is_digit(u8 c) { return c >= '0' && c <= '9'; }

static void skip_ws(json_cursor *c) {
    while (c->pos < c->len) {
        u8 ch = c->data[c->pos];
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') {
            c->pos++;
        } else {
            break;
        }
    }
}

static int expect_char(json_cursor *c, u8 expected) {
    skip_ws(c);
    if (c->pos >= c->len || c->data[c->pos] != expected) {
        return 0;
    }
    c->pos++;
    return 1;
}

static int hex_value(u8 ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

static int read_hex4(json_cursor *c, u32 *value) {
    u32 result = 0;
    for (u32 i = 0; i < 4; i++) {
        if (c->pos >= c->len) {
            return 0;
        }
        int digit = hex_value(c->data[c->pos++]);
        if (digit < 0) {
            return 0;
        }
        result = (result << 4) | (u32)digit;
    }
    *value = result;
    return 1;
}

static int append_codepoint(u8 *out, u32 cap, u32 *length, u32 codepoint) {
    u32 len = *length;
    if (codepoint <= 0x7f) {
        if (len >= cap) {
            return 0;
        }
        out[len++] = (u8)codepoint;
    } else if (codepoint <= 0x7ff) {
        if (len + 2 > cap) {
            return 0;
        }
        out[len++] = (u8)(0xc0 | (codepoint >> 6));
        out[len++] = (u8)(0x80 | (codepoint & 0x3f));
    } else if (codepoint <= 0xffff) {
        if (len + 3 > cap) {
            return 0;
        }
        out[len++] = (u8)(0xe0 | (codepoint >> 12));
        out[len++] = (u8)(0x80 | ((codepoint >> 6) & 0x3f));
        out[len++] = (u8)(0x80 | (codepoint & 0x3f));
    } else {
        if (len + 4 > cap) {
            return 0;
        }
        out[len++] = (u8)(0xf0 | (codepoint >> 18));
        out[len++] = (u8)(0x80 | ((codepoint >> 12) & 0x3f));
        out[len++] = (u8)(0x80 | ((codepoint >> 6) & 0x3f));
        out[len++] = (u8)(0x80 | (codepoint & 0x3f));
    }
    *length = len;
    return 1;
}

/* Parses a JSON string, decoding escapes. `cap` excludes the final NUL. */
static int parse_string_into(json_cursor *c, u8 *out, u32 cap, u32 *out_len) {
    u32 len = 0;
    if (!expect_char(c, '"')) {
        return 0;
    }
    while (c->pos < c->len) {
        u8 ch = c->data[c->pos++];
        if (ch == '"') {
            out[len] = 0;
            *out_len = len;
            return 1;
        }
        if (ch != '\\') {
            if (len >= cap) {
                return 0;
            }
            out[len++] = ch;
            continue;
        }
        if (c->pos >= c->len) {
            return 0;
        }
        u8 esc = c->data[c->pos++];
        if (esc == 'u') {
            u32 codepoint;
            if (!read_hex4(c, &codepoint)) {
                return 0;
            }
            if (codepoint >= 0xd800 && codepoint <= 0xdbff) {
                if (c->pos + 1 >= c->len || c->data[c->pos] != '\\' ||
                    c->data[c->pos + 1] != 'u') {
                    return 0;
                }
                c->pos += 2;
                u32 low;
                if (!read_hex4(c, &low) || low < 0xdc00 || low > 0xdfff) {
                    return 0;
                }
                codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (low - 0xdc00);
            } else if (codepoint >= 0xdc00 && codepoint <= 0xdfff) {
                return 0;
            }
            if (!append_codepoint(out, cap, &len, codepoint)) {
                return 0;
            }
            continue;
        }
        u8 decoded;
        switch (esc) {
            case '"':
                decoded = '"';
                break;
            case '\\':
                decoded = '\\';
                break;
            case '/':
                decoded = '/';
                break;
            case 'b':
                decoded = 0x08;
                break;
            case 'f':
                decoded = 0x0c;
                break;
            case 'n':
                decoded = '\n';
                break;
            case 'r':
                decoded = '\r';
                break;
            case 't':
                decoded = '\t';
                break;
            default:
                return 0;
        }
        if (len >= cap) {
            return 0;
        }
        out[len++] = decoded;
    }
    return 0;
}

static int skip_string(json_cursor *c) {
    if (!expect_char(c, '"')) {
        return 0;
    }
    while (c->pos < c->len) {
        u8 ch = c->data[c->pos++];
        if (ch == '"') {
            return 1;
        }
        if (ch != '\\') {
            continue;
        }
        if (c->pos >= c->len) {
            return 0;
        }
        u8 esc = c->data[c->pos++];
        if (esc == 'u') {
            for (u32 i = 0; i < 4; i++) {
                if (c->pos >= c->len || hex_value(c->data[c->pos++]) < 0) {
                    return 0;
                }
            }
        } else if (esc != '"' && esc != '\\' && esc != '/' && esc != 'b' && esc != 'f' &&
                   esc != 'n' && esc != 'r' && esc != 't') {
            return 0;
        }
    }
    return 0;
}

static int match_literal(json_cursor *c, const char *literal) {
    for (u32 i = 0; literal[i] != 0; i++) {
        if (c->pos >= c->len || c->data[c->pos] != (u8)literal[i]) {
            return 0;
        }
        c->pos++;
    }
    return 1;
}

static int skip_value(json_cursor *c) {
    skip_ws(c);
    if (c->pos >= c->len) {
        return 0;
    }
    u8 ch = c->data[c->pos];
    if (ch == '"') {
        return skip_string(c);
    }
    if (ch == '{' || ch == '[') {
        u8 close = ch == '{' ? '}' : ']';
        c->pos++;
        skip_ws(c);
        if (c->pos < c->len && c->data[c->pos] == close) {
            c->pos++;
            return 1;
        }
        for (;;) {
            if (ch == '{') {
                if (!skip_string(c)) {
                    return 0;
                }
                if (!expect_char(c, ':')) {
                    return 0;
                }
            }
            if (!skip_value(c)) {
                return 0;
            }
            skip_ws(c);
            if (c->pos >= c->len) {
                return 0;
            }
            u8 sep = c->data[c->pos++];
            if (sep == close) {
                return 1;
            }
            if (sep != ',') {
                return 0;
            }
        }
    }
    if (ch == 't') {
        return match_literal(c, "true");
    }
    if (ch == 'f') {
        return match_literal(c, "false");
    }
    if (ch == 'n') {
        return match_literal(c, "null");
    }
    if (ch == '-' || is_digit(ch)) {
        c->pos++;
        while (c->pos < c->len) {
            u8 next = c->data[c->pos];
            if (is_digit(next) || next == '-' || next == '+' || next == '.' || next == 'e' ||
                next == 'E') {
                c->pos++;
            } else {
                break;
            }
        }
        return 1;
    }
    return 0;
}

static int bytes_equal(const u8 *data, u32 len, const char *literal) {
    u32 i = 0;
    while (literal[i] != 0) {
        if (i >= len || data[i] != (u8)literal[i]) {
            return 0;
        }
        i++;
    }
    return i == len;
}

static int parse_admin(json_cursor *c) {
    if (!expect_char(c, '{')) {
        return 0;
    }
    skip_ws(c);
    if (c->pos < c->len && c->data[c->pos] == '}') {
        c->pos++;
        return 1;
    }
    for (;;) {
        u8 key[32];
        u32 key_len = 0;
        if (!parse_string_into(c, key, sizeof(key) - 1, &key_len)) {
            return 0;
        }
        if (!expect_char(c, ':')) {
            return 0;
        }
        if (bytes_equal(key, key_len, "name")) {
            if (!parse_string_into(c, admin_name, sizeof(admin_name) - 1, &admin_name_len)) {
                return 0;
            }
        } else if (bytes_equal(key, key_len, "version")) {
            if (!parse_string_into(c, admin_version, sizeof(admin_version) - 1,
                                   &admin_version_len)) {
                return 0;
            }
        } else if (bytes_equal(key, key_len, "description")) {
            if (!parse_string_into(c, admin_description, sizeof(admin_description) - 1,
                                   &admin_description_len)) {
                return 0;
            }
        } else if (!skip_value(c)) {
            return 0;
        }
        skip_ws(c);
        if (c->pos >= c->len) {
            return 0;
        }
        u8 sep = c->data[c->pos++];
        if (sep == '}') {
            return 1;
        }
        if (sep != ',') {
            return 0;
        }
    }
}

static int parse_request(u32 len) {
    json_cursor c = {requestbuf, len, 0};
    admin_name_len = 0;
    admin_version_len = 0;
    admin_description_len = 0;
    request_kind_len = 0;
    request_operation_len = 0;

    if (!expect_char(&c, '{')) {
        return 0;
    }
    skip_ws(&c);
    if (c.pos < c.len && c.data[c.pos] == '}') {
        c.pos++;
        return 1;
    }
    for (;;) {
        u8 key[32];
        u32 key_len = 0;
        if (!parse_string_into(&c, key, sizeof(key) - 1, &key_len)) {
            return 0;
        }
        if (!expect_char(&c, ':')) {
            return 0;
        }
        if (bytes_equal(key, key_len, "operation")) {
            if (!parse_string_into(&c, request_operation, sizeof(request_operation) - 1,
                                   &request_operation_len)) {
                return 0;
            }
        } else if (bytes_equal(key, key_len, "kind")) {
            if (!parse_string_into(&c, request_kind, sizeof(request_kind) - 1,
                                   &request_kind_len)) {
                return 0;
            }
        } else if (bytes_equal(key, key_len, "admin")) {
            if (!parse_admin(&c)) {
                return 0;
            }
        } else if (!skip_value(&c)) {
            return 0;
        }
        skip_ws(&c);
        if (c.pos >= c.len) {
            return 0;
        }
        u8 sep = c.data[c.pos++];
        if (sep == '}') {
            return 1;
        }
        if (sep != ',') {
            return 0;
        }
    }
}

static void write_output(u32 len) {
    iovec out = {output, len};
    u32 written = 0;
    fd_write(1, &out, 1, &written);
}

static void write_describe(void) {
    static const u8 fallback_name[] = "wasm-proc";
    static const u8 fallback_version[] = "0.2.1";
    static const u8 fallback_kind[] = "info_provider";
    static const u8 fallback_description[] =
        "Load average, memory usage and uptime read from /proc (freestanding C)";
    const u8 *name = admin_name_len > 0 ? admin_name : fallback_name;
    u32 name_len = admin_name_len > 0 ? admin_name_len : sizeof(fallback_name) - 1;
    const u8 *version = admin_version_len > 0 ? admin_version : fallback_version;
    u32 version_len = admin_version_len > 0 ? admin_version_len : sizeof(fallback_version) - 1;
    const u8 *kind = request_kind_len > 0 ? request_kind : fallback_kind;
    u32 kind_len = request_kind_len > 0 ? request_kind_len : sizeof(fallback_kind) - 1;
    const u8 *description =
        admin_description_len > 0 ? admin_description : fallback_description;
    u32 description_len =
        admin_description_len > 0 ? admin_description_len : sizeof(fallback_description) - 1;

    u32 pos = 0;
    pos = append(pos, "{\"name\":");
    pos = append_json_string(pos, name, name_len);
    pos = append(pos, ",\"version\":");
    pos = append_json_string(pos, version, version_len);
    pos = append(pos, ",\"kind\":");
    pos = append_json_string(pos, kind, kind_len);
    pos = append(pos, ",\"description\":");
    pos = append_json_string(pos, description, description_len);
    pos = append(pos, ",\"options\":[]}");
    write_output(pos);
}

/* Finds `prefix` in filebuf and returns the first integer after it. */
static u32 parse_field(const char *prefix, u32 prefix_len) {
    for (u32 i = 0; filebuf[i] != 0; i++) {
        u32 match = 1;
        for (u32 j = 0; j < prefix_len; j++) {
            if (filebuf[i + j] != (u8)prefix[j]) {
                match = 0;
                break;
            }
        }
        if (!match) {
            continue;
        }
        u32 k = i + prefix_len;
        while (filebuf[k] != 0 && !is_digit(filebuf[k])) {
            k++;
        }
        u32 value = 0;
        while (is_digit(filebuf[k])) {
            value = value * 10 + (u32)(filebuf[k] - '0');
            k++;
        }
        return value;
    }
    return 0;
}

__attribute__((export_name("_start")))
void _start(void) {
    u32 request_len = read_stdin();
    if (request_len > 0 && parse_request(request_len) &&
        bytes_equal(request_operation, request_operation_len, "describe")) {
        write_describe();
        return;
    }

    u32 pos = 0;
    pos = append(pos, "{\"lines\":[");

    u32 n = read_proc("loadavg", 7);
    if (n > 0) {
        pos = append(pos, "\"load: ");
        u32 spaces = 0;
        for (u32 i = 0; i < n && spaces < 3; i++) {
            if (filebuf[i] == ' ') {
                spaces++;
                if (spaces == 3) {
                    break;
                }
            }
            output[pos++] = filebuf[i];
        }
        pos = append(pos, "\",");
    }

    n = read_proc("uptime", 6);
    if (n > 0) {
        u32 seconds = 0;
        for (u32 i = 0; is_digit(filebuf[i]); i++) {
            seconds = seconds * 10 + (u32)(filebuf[i] - '0');
        }
        u32 days = seconds / 86400;
        u32 hours = (seconds % 86400) / 3600;
        u32 minutes = (seconds % 3600) / 60;
        pos = append(pos, "\"uptime: ");
        if (days > 0) {
            pos = append_u32(pos, days);
            pos = append(pos, "d ");
        }
        pos = append_u32(pos, hours);
        pos = append(pos, "h ");
        pos = append_u32(pos, minutes);
        pos = append(pos, "m\",");
    }

    n = read_proc("meminfo", 7);
    if (n > 0) {
        u32 total = parse_field("MemTotal:", 9);
        u32 available = parse_field("MemAvailable:", 13);
        if (total > 0) {
            u32 used = total > available ? total - available : 0;
            pos = append(pos, "\"memory: ");
            pos = append_u32(pos, used * 100 / total);
            pos = append(pos, "% used (");
            pos = append_gib(pos, used);
            pos = append(pos, " / ");
            pos = append_gib(pos, total);
            pos = append(pos, ")\"");
        }
    }

    /* Trim a possible trailing comma. */
    if (output[pos - 1] == ',') {
        pos--;
    }
    pos = append(pos, "]}");

    write_output(pos);
}
