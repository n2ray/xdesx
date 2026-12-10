// SPDX-License-Identifier: GPL-3.0-only
package org.json;

/** Text in, JSONObject/JSONArray/String/Long/Double/Boolean/null out, and back again: what the harness needs. */
final class Json {
    private final String text;
    private int at;

    private Json(String text) { this.text = text; }

    static Object parse(String text) throws JSONException {
        Json json = new Json(text);
        Object value = json.value();
        json.space();
        if (json.at != text.length()) throw new JSONException("trailing text at " + json.at);
        return value;
    }

    /** A value as the store keeps it: the two containers, and the scalars JSON has. */
    static Object storable(Object value) throws JSONException {
        if (value == null || value instanceof String || value instanceof Boolean || value instanceof JSONObject
                || value instanceof JSONArray || value instanceof Number) return value;
        throw new JSONException("cannot store a " + value.getClass().getName());
    }

    static long integer(Object value) throws JSONException {
        if (value instanceof Number) return ((Number)value).longValue();
        if (value instanceof String) {
            try {
                return Long.parseLong((String)value);
            } catch (NumberFormatException notANumber) {
                throw new JSONException("not an integer: " + value);
            }
        }
        throw new JSONException("not an integer: " + value);
    }

    static String write(Object value) throws JSONException {
        StringBuilder out = new StringBuilder();
        write(value, out);
        return out.toString();
    }

    private static void write(Object value, StringBuilder out) throws JSONException {
        if (value == null) {
            out.append("null");
        } else if (value instanceof String) {
            out.append('"');
            for (char c : ((String)value).toCharArray()) {
                if (c == '"' || c == '\\') out.append('\\').append(c);
                else if (c == '\n') out.append("\\n");
                else if (c < 0x20) out.append(String.format("\\u%04x", (int)c));
                else out.append(c);
            }
            out.append('"');
        } else if (value instanceof JSONObject) {
            out.append('{');
            boolean first = true;
            for (java.util.Map.Entry<String,Object> member : ((JSONObject)value).members().entrySet()) {
                if (!first) out.append(',');
                first = false;
                write(member.getKey(), out);
                out.append(':');
                write(member.getValue(), out);
            }
            out.append('}');
        } else if (value instanceof JSONArray) {
            out.append('[');
            for (int i = 0; i < ((JSONArray)value).length(); i++) {
                if (i > 0) out.append(',');
                write(((JSONArray)value).values().get(i), out);
            }
            out.append(']');
        } else {
            out.append(value);
        }
    }

    private void space() {
        while (at < text.length() && Character.isWhitespace(text.charAt(at))) at++;
    }

    private Object value() throws JSONException {
        space();
        if (at >= text.length()) throw new JSONException("nothing at " + at);
        char c = text.charAt(at);
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') return string();
        if (text.startsWith("true", at)) { at += 4; return Boolean.TRUE; }
        if (text.startsWith("false", at)) { at += 5; return Boolean.FALSE; }
        if (text.startsWith("null", at)) { at += 4; return null; }
        return number();
    }

    private JSONObject object() throws JSONException {
        JSONObject out = new JSONObject();
        at++;   // {
        space();
        if (at < text.length() && text.charAt(at) == '}') { at++; return out; }
        while (true) {
            space();
            String key = string();
            space();
            expect(':');
            out.put(key, value());
            space();
            if (at < text.length() && text.charAt(at) == ',') { at++; continue; }
            expect('}');
            return out;
        }
    }

    private JSONArray array() throws JSONException {
        JSONArray out = new JSONArray();
        at++;   // [
        space();
        if (at < text.length() && text.charAt(at) == ']') { at++; return out; }
        while (true) {
            out.put(value());
            space();
            if (at < text.length() && text.charAt(at) == ',') { at++; continue; }
            expect(']');
            return out;
        }
    }

    private void expect(char c) throws JSONException {
        space();
        if (at >= text.length() || text.charAt(at) != c) throw new JSONException("expected " + c + " at " + at);
        at++;
    }

    private String string() throws JSONException {
        space();
        if (at >= text.length() || text.charAt(at) != '"') throw new JSONException("expected a string at " + at);
        at++;
        StringBuilder out = new StringBuilder();
        while (true) {
            if (at >= text.length()) throw new JSONException("unterminated string");
            char c = text.charAt(at++);
            if (c == '"') return out.toString();
            if (c != '\\') { out.append(c); continue; }
            if (at >= text.length()) throw new JSONException("unterminated escape");
            char escape = text.charAt(at++);
            switch (escape) {
                case 'n': out.append('\n'); break;
                case 't': out.append('\t'); break;
                case 'r': out.append('\r'); break;
                case 'b': out.append('\b'); break;
                case 'f': out.append('\f'); break;
                case 'u':
                    if (at + 4 > text.length()) throw new JSONException("truncated \\u escape");
                    out.append((char)Integer.parseInt(text.substring(at, at + 4), 16));
                    at += 4;
                    break;
                default: out.append(escape);   // \" \\ \/
            }
        }
    }

    private Object number() throws JSONException {
        int start = at;
        while (at < text.length() && "+-.eE0123456789".indexOf(text.charAt(at)) >= 0) at++;
        String digits = text.substring(start, at);
        try {
            if (digits.indexOf('.') < 0 && digits.indexOf('e') < 0 && digits.indexOf('E') < 0) return Long.parseLong(digits);
            return Double.parseDouble(digits);
        } catch (NumberFormatException notANumber) {
            throw new JSONException("not a number at " + start + ": '" + digits + "'");
        }
    }
}
