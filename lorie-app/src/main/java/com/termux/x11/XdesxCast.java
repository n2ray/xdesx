// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.Activity;
import android.app.Dialog;
import android.text.InputType;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.Toast;
import com.termux.x11.app.R;
import java.util.HashSet;
import java.util.function.IntConsumer;

/** Phone-side receiver chooser. A projector only needs to display the pairing code. */
final class XdesxCast implements WirelessDisplay.Listener {
    private final Activity host;
    private final SettingsUi ui;
    private final WirelessDisplay wireless;
    private final IntConsumer output;
    private Dialog dialog, form;
    private boolean closed;

    XdesxCast(Activity host,IntConsumer output){
        this.host=host;
        this.output=output;
        ui=new SettingsUi(host);
        wireless=WirelessDisplay.get(host);
        wireless.useAsDesktopOutput();
        wireless.setListener(this);
        WebServer.get(host).setListener(this::onWirelessMessage);
        AudioRoute.get(host).setWireless(wireless.capturesSound());
    }
    /** One of its two text fields is open on the phone: the physical keyboard types there. */
    boolean typing(){return form!=null && form.isShowing();}
    void show(){
        if(closed)return;
        dismiss();
        LinearLayout body=new LinearLayout(host);
        body.setOrientation(LinearLayout.VERTICAL);
        WirelessFinder finder=new WirelessFinder(host);
        if(wireless.isActive()){
            LinearLayout current=ui.card(body);
            ui.stopRowIn(current,host.getString(R.string.xd_wireless_stop,wireless.receiverName()),null,()->{
                dismiss();
                wireless.stop();
            });
        }else{
            LinearLayout nearby=ui.section(body,host.getString(R.string.xd_wireless_nearby));
            android.widget.TextView status=Style.label(host,host.getString(R.string.xd_wireless_searching),Style.TEXT_DIM,Style.TEXT_SMALL+1);
            nearby.addView(status);
            LinearLayout manual=ui.card(body);
            ui.accentRow(manual,host.getString(R.string.xd_wireless_address),host.getString(R.string.xd_wireless_address_note),this::address);
            HashSet<String> seen=new HashSet<>();
            finder.start(r->{
                if(!seen.add(r.host+"@"+r.port))return;
                status.setVisibility(View.GONE);
                ui.linkRow(nearby,r.name,r.host,"",()->connect(r.host,r.port,r.name));
            });
            status.postDelayed(()->{if(seen.isEmpty())status.setText(R.string.xd_wireless_none);},8000);
        }
        Dialog page=ui.page(host.getString(R.string.xu_project_receiver),body);
        dialog=page;
        page.setOnDismissListener(d->{finder.stop();if(dialog==page)dialog=null;});
    }
    private void address(){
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
                        wireless.start(name,port<0?WirelessDisplay.PORT:port,null);
                        return true;
                    }catch(Exception invalid){onWirelessMessage(host.getString(R.string.xu_invalid_receiver));return false;}
                },null);
    }
    private void connect(String name,int port,String label){dismiss();wireless.start(name,port,label);}
    private void dismiss(){if(dialog!=null){dialog.dismiss();dialog=null;}}
    @Override public void onWirelessPairing(String name,boolean retry,WirelessDisplay.Pairing reply){
        dismiss();
        dialog=form=ui.codeInput(host.getString(R.string.xd_wireless_pair_title,name),
                host.getString(retry?R.string.xd_wireless_code_wrong:R.string.xd_wireless_code_note,name),
                4,host.getString(R.string.xd_wireless_pair),code->{reply.answer(code);return true;},()->reply.answer(null));
    }
    @Override public void onWirelessDisplay(int id){output.accept(id);}
    @Override public void onWirelessChanged(){
        AudioRoute.get(host).setWireless(wireless.capturesSound());
        if(!wireless.isActive())dismiss();
    }
    @Override public void onWirelessMessage(String message){Toast.makeText(host,message,Toast.LENGTH_LONG).show();}
    void close(){closed=true;WebServer.get(host).setListener(null);WebServer.get(host).stop();wireless.setListener(null);dismiss();if(wireless.isActive())wireless.stop();}
}
