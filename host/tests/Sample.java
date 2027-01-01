package io.github.hcy917.cardstudio;
import java.io.*;
import java.util.*;

public class Sample {
    public static void main(String[] args) throws IOException {
        Map<String,byte[]> files=new LinkedHashMap<>();
        int[] pixels=new int[Bpack.W*Bpack.H];
        for (int j=0;j<args.length;j++) {
            for(int y=0;y<Bpack.H;y++) for(int x=0;x<Bpack.W;x++) {
                int col=(x+40*j)%368;
                int c=(col-258)*(col-258)+(y-81)*(y-81)<42*42?0xffffce78:0xff738bd1;
                if(y>127+25*Math.sin(col/60.0)) c=0xff41777b;
                if(y>165+30*Math.sin(col/77.0+2)) c=0xff173945;
                pixels[y*Bpack.W+x]=c;
            }
            files.put(args[j],Bpack.encode(pixels));
        }
        Bpack.write(System.out,"暮色山谷",files);
    }
}
