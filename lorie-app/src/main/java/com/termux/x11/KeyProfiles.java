// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.util.ArrayList;
import java.util.List;

/**
 * The key bar's named sets of keys and which one it shows. There is always at least one. Saved as text: the current
 * one's index on the first line, then a line per profile, its name and its keys with a tab between them.
 */
final class KeyProfiles {
    static final int NAME_MAX=20;
    static final String START="Esc Tab Ctrl Alt ← ↓ ↑ → ↵";
    /** Name, keys. An empty name is the first profile's until it is renamed: shown in the user's language. */
    private final List<String[]> list=new ArrayList<>();
    private int current;

    /** @param single the one key order from before profiles, used while there are none; null if never changed */
    KeyProfiles(String saved,String single){
        if(saved!=null)try{
            String[] lines=saved.split("\n");
            int chosen=Integer.parseInt(lines[0]);
            for(int i=1;i<lines.length;i++){
                String[] profile=lines[i].split("\t",-1);
                if(profile.length==2)list.add(profile);
            }
            select(chosen);
        }catch(NumberFormatException broken){list.clear();}
        if(list.isEmpty())list.add(new String[]{"",single==null ? START : single});
    }

    String save(){
        StringBuilder out=new StringBuilder().append(current);
        for(String[] p:list)out.append('\n').append(p[0]).append('\t').append(p[1]);
        return out.toString();
    }

    int size(){return list.size();}
    int current(){return current;}
    String name(int i){return list.get(i)[0];}
    String keys(){return list.get(current)[1];}
    void setKeys(String keys){list.get(current)[1]=keys;}
    void select(int i){current=Math.max(0,Math.min(i,list.size()-1));}

    /** A name as it is kept: one line, no tabs. */
    static String clean(String name){return name.replaceAll("\\s+"," ").trim();}

    /** @param except the profile being renamed, -1 for a new one; unnamed what an empty name is shown as */
    boolean accepts(String name,int except,String unnamed){
        name=clean(name);
        if(name.isEmpty() || name.codePointCount(0,name.length())>NAME_MAX)return false;
        for(int i=0;i<list.size();i++)
            if(i!=except && name.equalsIgnoreCase(name(i).isEmpty() ? unnamed : name(i)))return false;
        return true;
    }

    /** A new profile goes last and becomes the current one. */
    void add(String name,String keys){
        list.add(new String[]{clean(name),keys});
        current=list.size()-1;
    }
    void rename(String name){list.get(current)[0]=clean(name);}
    boolean canMove(int by){return current+by>=0 && current+by<list.size();}
    void move(int by){
        if(!canMove(by))return;
        list.add(current+by,list.remove(current));
        current+=by;
    }
    void delete(){
        if(list.size()<2)return;
        list.remove(current);
        select(current-1);
    }
}
