// SPDX-License-Identifier: GPL-3.0-only
package org.json;

import java.util.ArrayList;

/** The harness's JSONArray; {@link JSONObject} says why the harness brings its own org.json. */
public class JSONArray {
    private final ArrayList<Object> values = new ArrayList<>();

    public JSONArray() {}

    public JSONArray(String text) throws JSONException {
        Object value = Json.parse(text);
        if (!(value instanceof JSONArray)) throw new JSONException("not an array: " + text);
        values.addAll(((JSONArray)value).values);
    }

    /** The values, for Json.write. */
    ArrayList<Object> values() { return values; }

    public JSONArray put(Object value) throws JSONException {
        values.add(Json.storable(value));
        return this;
    }

    public int length() { return values.size(); }

    public Object get(int index) throws JSONException {
        if (index < 0 || index >= values.size()) throw new JSONException("index " + index + " of " + values.size());
        return values.get(index);
    }

    public JSONObject getJSONObject(int index) throws JSONException {
        Object value = get(index);
        if (!(value instanceof JSONObject)) throw new JSONException("index " + index + " is not an object");
        return (JSONObject)value;
    }

    public JSONArray getJSONArray(int index) throws JSONException {
        Object value = get(index);
        if (!(value instanceof JSONArray)) throw new JSONException("index " + index + " is not an array");
        return (JSONArray)value;
    }

    public String getString(int index) throws JSONException {
        Object value = get(index);
        if (!(value instanceof String)) throw new JSONException("index " + index + " is not a string");
        return (String)value;
    }

    public long getLong(int index) throws JSONException { return Json.integer(get(index)); }

    public int getInt(int index) throws JSONException { return (int)Json.integer(get(index)); }

    @Override public String toString() {
        try {
            return Json.write(this);
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }
}
