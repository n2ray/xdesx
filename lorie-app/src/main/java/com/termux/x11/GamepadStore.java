// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import com.termux.x11.app.R;
import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The gamepad's layouts (GAMEPAD.md §6.5): the built-in ones, as changed, and the player's own, in one JSON array;
 * which layout each app uses; whether presses tick.
 */
final class GamepadStore {
    private static final String TAG = "XdesxGamepad";
    private static final String PREFS = "gamepad", LAYOUTS = "layouts", FOR = "layout_for_", HAPTICS = "haptics";

    private final SharedPreferences prefs;
    private final String namePattern;
    private final List<GamepadLayout> layouts = new ArrayList<>();

    GamepadStore(Context c) {
        prefs = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        namePattern=c.getString(R.string.xd_pad_name_n);
        load();
        addTemplate(GamepadLayout.KEYBOARD, c.getString(R.string.xd_pad_keyboard));
        addTemplate(GamepadLayout.SIMPLE, c.getString(R.string.xd_pad_simple));
        addTemplate(GamepadLayout.FIGHT, c.getString(R.string.xd_pad_fight_layout));
        addTemplate(GamepadLayout.NINTENDO, c.getString(R.string.xd_pad_switch_layout));
        addTemplate(GamepadLayout.STANDARD, c.getString(R.string.xd_pad_standard));
    }

    private void load() {
        layouts.clear();
        try {
            JSONArray a = new JSONArray(prefs.getString(LAYOUTS, "[]"));
            for (int i = 0; i < a.length(); i++) {
                try {
                    GamepadLayout l = GamepadLayout.fromJson(a.getJSONObject(i));
                    if (find(l.id) == null) layouts.add(l);
                } catch (JSONException e) {
                    Log.w(TAG, "layout " + i + " left out", e);
                }
            }
        } catch (JSONException e) {
            Log.w(TAG, "layouts unreadable", e);
        }
    }

    private void addTemplate(String id, String name) {
        GamepadLayout template=find(id);
        if (template==null) template=new GamepadLayout(id,name);
        else layouts.remove(template);
        template.name=name;
        layouts.add(0,template);
    }

    void save() {
        try {
            prefs.edit().putString(LAYOUTS, GamepadLayout.toJson(layouts).toString()).apply();
        } catch (JSONException e) {
            Log.w(TAG, "layouts not saved", e);
        }
    }

    List<GamepadLayout> all() {
        return layouts;
    }

    GamepadLayout find(String id) {
        for (GamepadLayout l : layouts) if (l.id.equals(id)) return l;
        return null;
    }

    /** Explicit choices take precedence, including a deliberate return to the Xbox layout. */
    GamepadLayout forApp(String pkg, boolean custom) {
        GamepadLayout l = pkg != null ? find(prefs.getString(FOR + pkg, null)) : null;
        return l != null ? l : find(GamepadLayout.recommended(pkg,custom));
    }

    /** Menu changes take the same private copy as committing an edit of a stock layout. */
    GamepadLayout forEditing(String pkg, GamepadLayout layout) {
        if (!GamepadLayout.builtIn(layout.id)) return layout;
        GamepadLayout copy=layout.copy("u"+System.currentTimeMillis(),nextName(namePattern));
        layouts.add(copy);
        useFor(pkg,copy);
        return copy;
    }

    void useFor(String pkg, GamepadLayout l) {
        if (pkg != null) prefs.edit().putString(FOR + pkg, l.id).apply();
    }

    /** A copy of l under a new name, added after the others. */
    GamepadLayout add(GamepadLayout from, String name) {
        GamepadLayout l = from.copy("u" + System.currentTimeMillis(), name);
        layouts.add(l);
        save();
        return l;
    }

    /** Only the player's own. */
    boolean remove(GamepadLayout l) {
        if (GamepadLayout.builtIn(l.id)) return false;
        layouts.remove(l);
        save();
        return true;
    }

    /** A layout given as JSON (the clipboard), added as a new one. Null when it is not one. */
    GamepadLayout paste(String json, String name, boolean android) {
        if (json == null || json.length()>16384) return null;
        try {
            GamepadLayout read = GamepadLayout.fromJson(new JSONObject(json.trim()));
            if (!android && read.needsAndroid()) return null;
            return add(read, name != null ? name : read.name);
        } catch (JSONException e) {
            return null;
        }
    }

    String copyText(GamepadLayout l) {
        try {
            return l.toJson().toString();
        } catch (JSONException e) {
            return null;
        }
    }

    /** "布局 N": the first N no layout has. */
    String nextName(String pattern) {
        for (int n = 1; ; n++) {
            String name = String.format(pattern, n);
            boolean taken = false;
            for (GamepadLayout l : layouts) taken |= l.name.equals(name);
            if (!taken) return name;
        }
    }

    boolean haptics() {
        return prefs.getBoolean(HAPTICS, true);
    }

    void setHaptics(boolean on) {
        prefs.edit().putBoolean(HAPTICS, on).apply();
    }
}
