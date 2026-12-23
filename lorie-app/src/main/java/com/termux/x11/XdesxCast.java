// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.Activity;
import android.app.Dialog;
import android.text.InputType;
import android.widget.Toast;
import com.termux.x11.app.R;
import java.util.LinkedHashMap;
import java.util.function.IntConsumer;

/**
 * The wireless display: a browser (WebServer) or xdesx Receiver, one at a time, and neither while the desktop is on a
 * cable. XdesxPhoneControls shows it; only the address and the pairing code have dialogs of their own here.
 */
final class XdesxCast implements WirelessDisplay.Listener {
    private final Activity host;
    private final SettingsUi ui;
    private final WirelessDisplay wireless;
    private final IntConsumer output;
    private final Runnable changed, typingChanged;
    private final WirelessFinder finder;
    private final android.os.Handler later=new android.os.Handler(android.os.Looper.getMainLooper());
    private final LinkedHashMap<String,WirelessFinder.Receiver> found=new LinkedHashMap<>();
    private final Runnable gaveUp=this::searchedLongEnough;
    private Dialog dialog, form;
    private boolean closed, searching, searched;

    XdesxCast(Activity host,IntConsumer output,Runnable changed,Runnable typingChanged){
        this.typingChanged=typingChanged;
        this.host=host;
        this.output=output;
        this.changed=changed;
        ui=new SettingsUi(host);
        finder=new WirelessFinder(host);
        wireless=WirelessDisplay.get(host);
        wireless.useAsDesktopOutput();
        wireless.setListener(this);
        WebServer.get(host).setListener(this::onWirelessMessage);
        AudioRoute.get(host).setWireless(wireless.capturesSound());
    }
    /** One of its two text fields is open on the phone: the physical keyboard types there. */
    boolean typing(){return form!=null && form.isShowing();}
    boolean active(){return wireless.isActive();}
    boolean connecting(){return wireless.state()==WirelessDisplay.CONNECTING;}
    String name(){return wireless.receiverName();}
    /** The browser's server stays on: it can connect again. */
    void disconnect(){wireless.stop();}

    /** The connected browser works the desktop too, see WirelessDisplay. */
    boolean offersReceiverTouch(){return wireless.offersReceiverTouch();}
    boolean receiverTouch(){return wireless.receiverTouch();}
    void setReceiverTouch(boolean on){wireless.setReceiverTouch(on);}
    boolean control(){return wireless.webControl();}
    void setControl(boolean on){wireless.setWebControl(on);}

    boolean web(){return WebServer.get(host).isRunning();}
    void setWeb(boolean on){
        // With the server off, an active session is a receiver's
        if(on && !web())wireless.stop();
        if(on)WebServer.get(host).start();else WebServer.get(host).stop();
    }
    /** The desktop is on a cable now. Nothing comes back by itself when that is pulled. */
    void yieldToCable(){
        if(!active() && !web())return;
        WebServer.get(host).stop();
        wireless.stop();
        dismiss();
        onWirelessMessage(host.getString(R.string.xu_wireless_yielded));
        changed.run();
    }

    java.util.Collection<WirelessFinder.Receiver> found(){return found.values();}
    /** Some time without a receiver: say so, but go on looking. */
    boolean searched(){return searched;}
    void search(boolean on){
        if(on==searching || closed)return;
        searching=on;
        later.removeCallbacks(gaveUp);
        if(!on){finder.stop();return;}
        found.clear();
        searched=false;
        finder.start(r->{if(found.put(r.host+"@"+r.port,r)==null)changed.run();});
        later.postDelayed(gaveUp,8000);
    }
    private void searchedLongEnough(){searched=true;if(found.isEmpty())changed.run();}
    void address(){
        dismiss();
        dialog=form=ui.input(host.getString(R.string.xd_wireless_address),host.getString(R.string.xd_wireless_address_note),
                "192.168.1.20",wireless.lastAddress(),InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI,
                host.getString(R.string.xd_wireless_connect),value->{
                    try{
                        java.net.URI endpoint=new java.net.URI("tcp://"+value);
                        String name=endpoint.getHost();
                        int port=endpoint.getPort();
                        if(name==null || endpoint.getUserInfo()!=null || !endpoint.getPath().isEmpty()
                                || endpoint.getQuery()!=null || endpoint.getFragment()!=null || port==0 || port>65535)
                            throw new IllegalArgumentException();
                        connect(name,port<0?WirelessDisplay.PORT:port,null);
                        later.post(typingChanged);
                        return true;
                    }catch(Exception invalid){onWirelessMessage(host.getString(R.string.xu_invalid_receiver));return false;}
                },typingChanged);
        // The controller may already have yielded focus, so opening the form
        // does not necessarily trigger an Activity window focus callback.
        typingChanged.run();
    }
    void connect(String name,int port,String label){
        dismiss();
        WebServer.get(host).stop();
        wireless.start(name,port,label);
    }
    private void dismiss(){if(dialog!=null){dialog.dismiss();dialog=null;}}
    @Override public void onWirelessPairing(String name,boolean retry,WirelessDisplay.Pairing reply){
        dismiss();
        dialog=form=ui.codeInput(host.getString(R.string.xd_wireless_pair_title,name),
                host.getString(retry?R.string.xd_wireless_code_wrong:R.string.xd_wireless_code_note,name),
                4,host.getString(R.string.xd_wireless_pair),code->{
                    reply.answer(code);
                    later.post(typingChanged);
                    return true;
                },()->{reply.answer(null);typingChanged.run();});
        typingChanged.run();
    }
    @Override public void onWirelessDisplay(int id){output.accept(id);}
    @Override public void onWirelessChanged(){
        AudioRoute.get(host).setWireless(wireless.capturesSound());
        if(!wireless.isActive())dismiss();
        changed.run();
    }
    @Override public void onWirelessMessage(String message){Toast.makeText(host,message,Toast.LENGTH_LONG).show();}
    void close(){search(false);closed=true;WebServer.get(host).setListener(null);WebServer.get(host).stop();wireless.setListener(null);dismiss();if(wireless.isActive())wireless.stop();}
}
