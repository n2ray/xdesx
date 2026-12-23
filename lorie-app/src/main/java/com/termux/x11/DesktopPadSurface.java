// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

/** Bake the opaque surface and dot into one tile. No gradient or second fill on redraw. */
final class DesktopPadSurface extends Drawable {
    private final Paint texture=new Paint();
    private final Paint marks=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path corners=new Path();
    private final float density;

    DesktopPadSurface(float density,boolean dark){
        this.density=density;
        marks.setStyle(Paint.Style.STROKE);
        marks.setStrokeWidth(2*density);
        marks.setColor(ClassicTheme.padCorner(dark));
        int step=Math.max(2,Math.round(15*density));
        Bitmap tile=Bitmap.createBitmap(step,step,Bitmap.Config.ARGB_8888);
        tile.eraseColor(ClassicTheme.padCenter(dark));
        Paint dot=new Paint(Paint.ANTI_ALIAS_FLAG);
        dot.setColor(ClassicTheme.padDot(dark));
        new Canvas(tile).drawCircle(step*.5f,step*.5f,.68f*density,dot);
        texture.setShader(new BitmapShader(tile,Shader.TileMode.REPEAT,Shader.TileMode.REPEAT));
    }
    @Override protected void onBoundsChange(Rect b){
        corners.rewind();
        if(Math.min(b.width(),b.height())<64*density)return;
        for(int x=1;x>=-1;x-=2) for(int y=1;y>=-1;y-=2){
            float left=(x>0?b.left:b.right)+x*15*density;
            float top=(y>0?b.top:b.bottom)+y*15*density;
            corners.moveTo(left+x*14*density,top);
            corners.lineTo(left+x*5*density,top);
            corners.quadTo(left,top,left,top+y*5*density);
            corners.lineTo(left,top+y*14*density);
        }
    }
    @Override public void draw(Canvas canvas){
        canvas.drawRect(getBounds(),texture);
        canvas.drawPath(corners,marks);
    }
    @Override public void setAlpha(int alpha){texture.setAlpha(alpha);marks.setAlpha(alpha);invalidateSelf();}
    @Override public void setColorFilter(ColorFilter filter){texture.setColorFilter(filter);marks.setColorFilter(filter);invalidateSelf();}
    @Override public int getOpacity(){return PixelFormat.TRANSLUCENT;}
}
