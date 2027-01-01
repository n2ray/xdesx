// SPDX-License-Identifier: GPL-3.0-only
package org.json;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The harness's org.json. android.jar carries the API but every method in it throws {@code RuntimeException("Stub!")},
 * so a JVM check that runs production code reading a JSON asset brings this instead: objects and arrays of strings,
 * numbers, booleans and null, parsed from text and written back as text.
 */
public class JSONObject {
    private final LinkedHashMap<String,Object> values = new LinkedHashMap<>();

    public JSONObject() {}

    public JSONObject(String text) throws JSONException {
        Object value = Json.parse(text);
        if (!(value instanceof JSONObject)) throw new JSONException("not an object: " + text);
        values.putAll(((JSONObject)value).values);
    }

    JSONObject(Map<String,Object> source) { values.putAll(source); }

    public JSONObject put(String key, Object value) throws JSONException {
        if (key == null) throw new JSONException("null key");
        values.put(key, Json.storable(value));
        return this;
    }

    public boolean has(String key) { return values.containsKey(key); }

    public Object get(String key) throws JSONException {
        if (!values.containsKey(key)) throw new JSONException("no key " + key);
        return values.get(key);
    }

    public JSONObject getJSONObject(String key) throws JSONException {
        Object value = get(key);
        if (!(value instanceof JSONObject)) throw new JSONException(key + " is not an object");
        return (JSONObject)value;
    }

    public JSONArray getJSONArray(String key) throws JSONException {
        Object value = get(key);
        if (!(value instanceof JSONArray)) throw new JSONException(key + " is not an array");
        return (JSONArray)value;
    }

    public String getString(String key) throws JSONException {
        Object value = get(key);
        if (!(value instanceof String)) throw new JSONException(key + " is not a string");
        return (String)value;
    }

    public String optString(String key) { return optString(key, ""); }

    public String optString(String key, String fallback) {
        Object value = values.get(key);
        return value == null ? fallback : value.toString();
    }

    public boolean optBoolean(String key, boolean fallback) {
        Object value = values.get(key);
        return value instanceof Boolean ? (Boolean)value : fallback;
    }

    public JSONObject optJSONObject(String key) {
        Object value=values.get(key);
        return value instanceof JSONObject ? (JSONObject)value : null;
    }

    public double getDouble(String key) throws JSONException {
        try { return Double.parseDouble(String.valueOf(get(key))); }
        catch (NumberFormatException e) { throw new JSONException("not a number: " + key); }
    }

    public double optDouble(String key, double fallback) {
        try { return getDouble(key); }
        catch (JSONException e) { return fallback; }
    }

    public long getLong(String key) throws JSONException { return Json.integer(get(key)); }

    public int getInt(String key) throws JSONException { return (int)Json.integer(get(key)); }

    public int length() { return values.size(); }

    @Override public String toString() {
        try {
            return Json.write(this);
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    /** The members, for Json.write. */
    LinkedHashMap<String,Object> members() { return values; }
}
