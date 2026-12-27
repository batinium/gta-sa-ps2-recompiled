// Offline reconstruction only. The installer independently checks package, version and signer.
package io.github.batinium.sarecomp;

import java.io.*;
import java.nio.file.*;
import java.security.*;

final class ApkDelta {
    private ApkDelta() {}

    private static MessageDigest sha() {
        try { return MessageDigest.getInstance("SHA-256"); }
        catch (NoSuchAlgorithmException impossible) { throw new IllegalStateException(impossible); }
    }

    static String digest(Path path) throws IOException {
        MessageDigest hash=sha();
        byte[] buffer=new byte[65536];
        try (InputStream in=Files.newInputStream(path)) {
            for(int n;(n=in.read(buffer))!=-1;)hash.update(buffer,0,n);
        }
        return hex(hash.digest());
    }

    private static String hex(byte[] data) {
        StringBuilder text=new StringBuilder();
        for(byte value:data)text.append(String.format("%02x",value&255));
        return text.toString();
    }

    private static void check(boolean ok) throws IOException {
        if(!ok)throw new IOException("Incompatible or damaged update");
    }

    static void apply(Path base,Path patch,Path out,String patchHash,String targetHash,long size) throws IOException {
        check(size>0 && size<=512L*1024*1024 && Files.size(patch)<size && digest(patch).equals(patchHash));
        try(DataInputStream in=new DataInputStream(new BufferedInputStream(Files.newInputStream(patch)));
            RandomAccessFile old=new RandomAccessFile(base.toFile(),"r")) {
            check(in.readInt()==0x44544431);
            byte[] id=new byte[32];
            in.readFully(id);
            check(hex(id).equals(digest(base)));
            in.readFully(id);
            check(hex(id).equals(targetHash) && in.readLong()==size);
            MessageDigest hash=sha();
            try(OutputStream target=new DigestOutputStream(
                    new BufferedOutputStream(Files.newOutputStream(out,StandardOpenOption.CREATE_NEW)),hash)) {
                byte[] bytes=new byte[65536];
                int count=0;
                long left=size;
                while(left>0) {
                    int length=in.readInt();
                    long remaining=Math.abs((long)length);
                    check(++count<=32768 && remaining>0 && remaining<=left);
                    if(length<0) {
                        long position=in.readLong();
                        check(position>=0 && position<=old.length()-remaining);
                        old.seek(position);
                    }
                    left-=remaining;
                    while(remaining>0) {
                        int n=(int)Math.min(remaining,bytes.length);
                        if(length<0)old.readFully(bytes,0,n);
                        else in.readFully(bytes,0,n);
                        target.write(bytes,0,n);
                        remaining-=n;
                    }
                }
                check(in.read()==-1);
            }
            check(hex(hash.digest()).equals(targetHash));
        }
    }
}
