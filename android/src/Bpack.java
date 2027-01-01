package io.github.hcy917.cardstudio;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

final class Bpack {
    static final int W=368, H=226;
    // LVGL v9 I8: 12-byte header, BGRA palette, then one index per pixel.
    // Reserve index zero for transparent corners. 6 x 7 x 6 colours with
    // ordered dithering avoids allocating a full true-colour image on device.
    static byte[] encode(int[] pixels) {
        if (pixels.length!=W*H) throw new IllegalArgumentException();
        byte[] b=new byte[1036+pixels.length];
        b[0]=25; b[1]=10; b[4]=b[8]=(byte)W; b[5]=b[9]=1; b[6]=(byte)H;
        for(int i=0;i<252;i++) {
            int j=16+4*i;
            b[j]=(byte)((i%6)*51); b[j+1]=(byte)((i/6%7)*255/6);
            b[j+2]=(byte)((i/42)*51); b[j+3]=(byte)255;
        }
        int[] matrix={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
        for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
            int dx=Math.max(0,15-Math.min(x,W-1-x)),dy=Math.max(0,15-Math.min(y,H-1-y));
            if(dx*dx+dy*dy>256) continue;
            int k=y*W+x,c=pixels[k],d=matrix[(y%4)*4+x%4]*16+7;
            int r=((c>>16&255)*5+d)/255,g=((c>>8&255)*6+d)/255,bl=((c&255)*5+d)/255;
            b[1036+k]=(byte)(1+r*42+g*6+bl);
        }
        return b;
    }
    static void write(OutputStream out, String name, Map<String,byte[]> files) throws IOException {
        if(files.isEmpty() || files.size()>17 || name.isEmpty() || name.matches("(?s).*[\\p{Cntrl}|].*") || name.getBytes(StandardCharsets.UTF_8).length>27)
            throw new IOException("包名限 27 字节，不含竖线或控制字符");
        String id="rw"+UUID.randomUUID().toString().substring(0,8);
        StringBuilder json=new StringBuilder("{\"id\":\""+id+"\",\"name\":\""+name.replace("\\","\\\\").replace("\"","\\\"")+"\",\"version\":\"1.0.0\",\"files\":[");
        for(Map.Entry<String,byte[]> e:files.entrySet()) {
            if(!e.getKey().matches("[a-z0-9_]+\\.bin")) throw new IOException("卡位名称无效");
            if(json.charAt(json.length()-1)!='[') json.append(',');
            json.append("{\"n\":\"").append(e.getKey()).append("\",\"s\":").append(e.getValue().length).append('}');
        }
        byte[] h=json.append("]}").toString().getBytes(StandardCharsets.UTF_8);
        out.write("BPPK1\n".getBytes(StandardCharsets.US_ASCII));
        for(int shift=0;shift<32;shift+=8) out.write(h.length>>>shift);
        out.write(h);
        for(byte[] bytes:files.values()) out.write(bytes);
    }
}
