// [android] A JSON object's top-level members as a map, for the small files the app reads (a GPU driver package's meta.json):
// strings, numbers, true / false and null are kept; an object or array value is checked and left out. Plain Java, so the
// JVM check runs it (org.json is Android's). Throws IllegalArgumentException on anything that is not an object of JSON.
package io.github.batinium.sarecomp;

import java.util.LinkedHashMap;
import java.util.Map;

final class FlatJson {
    private final String s;
    private int i;

    private FlatJson(String text) {
        s = text;
    }

    static Map<String, Object> parse(String text) {
        if (text != null && text.startsWith("﻿"))
            text = text.substring(1);
        FlatJson p = new FlatJson(text == null ? "" : text);
        p.ws();
        Map<String, Object> out = p.object(true);
        p.ws();
        if (p.i != p.s.length())
            throw new IllegalArgumentException("text after the object");
        return out;
    }

    private IllegalArgumentException bad(String what) {
        return new IllegalArgumentException(what + " at " + i);
    }

    private void ws() {
        while (i < s.length() && (s.charAt(i) == ' ' || s.charAt(i) == '\n' || s.charAt(i) == '\r' || s.charAt(i) == '\t'))
            i++;
    }

    private Map<String, Object> object(boolean keep) {
        if (i >= s.length() || s.charAt(i) != '{')
            throw bad("an object was expected");
        i++;
        Map<String, Object> m = new LinkedHashMap<>();
        ws();
        if (i < s.length() && s.charAt(i) == '}') {
            i++;
            return m;
        }
        for (;;) {
            ws();
            String key = string();
            ws();
            if (i >= s.length() || s.charAt(i) != ':')
                throw bad("':' was expected");
            i++;
            ws();
            Object v = value(keep);
            if (keep)
                m.put(key, v);
            ws();
            if (i >= s.length())
                throw bad("the object is not closed");
            char c = s.charAt(i++);
            if (c == '}')
                return m;
            if (c != ',')
                throw bad("',' or '}' was expected");
        }
    }

    private Object value(boolean keep) {
        if (i >= s.length())
            throw bad("a value was expected");
        char c = s.charAt(i);
        if (c == '"')
            return string();
        if (c == '{') {
            object(false);
            return null;
        }
        if (c == '[') {
            i++;
            ws();
            if (i < s.length() && s.charAt(i) == ']') {
                i++;
                return null;
            }
            for (;;) {
                ws();
                value(false);
                ws();
                if (i >= s.length())
                    throw bad("the array is not closed");
                char d = s.charAt(i++);
                if (d == ']')
                    return null;
                if (d != ',')
                    throw bad("',' or ']' was expected");
            }
        }
        if (s.startsWith("true", i)) {
            i += 4;
            return Boolean.TRUE;
        }
        if (s.startsWith("false", i)) {
            i += 5;
            return Boolean.FALSE;
        }
        if (s.startsWith("null", i)) {
            i += 4;
            return null;
        }
        int start = i;
        while (i < s.length() && "+-0123456789.eE".indexOf(s.charAt(i)) >= 0)
            i++;
        if (start == i)
            throw bad("a value was expected");
        try {
            double d = Double.parseDouble(s.substring(start, i));
            return d == Math.rint(d) && Math.abs(d) < 1e15 ? (Object) Long.valueOf((long) d) : (Object) Double.valueOf(d);
        } catch (NumberFormatException e) {
            throw bad("a number was expected");
        }
    }

    private String string() {
        if (i >= s.length() || s.charAt(i) != '"')
            throw bad("a string was expected");
        i++;
        StringBuilder b = new StringBuilder();
        while (i < s.length()) {
            char c = s.charAt(i++);
            if (c == '"')
                return b.toString();
            if (c != '\\') {
                b.append(c);
                continue;
            }
            if (i >= s.length())
                break;
            char e = s.charAt(i++);
            switch (e) {
                case 'n': b.append('\n'); break;
                case 't': b.append('\t'); break;
                case 'r': b.append('\r'); break;
                case 'b': b.append('\b'); break;
                case 'f': b.append('\f'); break;
                case '/': case '\\': case '"': b.append(e); break;
                case 'u':
                    if (i + 4 > s.length())
                        throw bad("a \\u escape is cut");
                    try {
                        b.append((char) Integer.parseInt(s.substring(i, i + 4), 16));
                    } catch (NumberFormatException x) {
                        throw bad("a bad \\u escape");
                    }
                    i += 4;
                    break;
                default: throw bad("a bad escape");
            }
        }
        throw bad("a string is not closed");
    }
}
