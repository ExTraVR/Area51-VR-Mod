using System; using System.IO; using System.Text; using System.Collections.Generic;
public static class Wv {
  public static int Rate; public static double[] Mono;
  public static string Load(string path){
    byte[] b=File.ReadAllBytes(path); int pos=12; int ch=0,bits=0; int dataAt=-1,dataLen=0;
    while(pos+8<=b.Length){ string id=Encoding.ASCII.GetString(b,pos,4); int len=BitConverter.ToInt32(b,pos+4);
      if(id=="fmt "){ ch=BitConverter.ToInt16(b,pos+10); Rate=BitConverter.ToInt32(b,pos+12); bits=BitConverter.ToInt16(b,pos+22); }
      if(id=="data"){ dataAt=pos+8; dataLen=Math.Min(len,b.Length-dataAt); break; }
      pos+=8+len+(len&1); }
    int frame=ch*bits/8; int n=dataLen/frame; Mono=new double[n];
    for(int i=0;i<n;i++){ double s=0; for(int c=0;c<ch;c++) s+=BitConverter.ToInt16(b,dataAt+i*frame+c*2)/32768.0; Mono[i]=s/ch; }
    return string.Format("{0} ch, {1} Hz, {2:F2} s",ch,Rate,(double)n/Rate); }
  public static string Env(double t0,double t1){ int w=Rate/100; var sb=new StringBuilder(); for(int i=(int)(t0*100);i<(int)(t1*100);i++){ double mx=0; for(int j=i*w;j<(i+1)*w&&j<Mono.Length;j++) mx=Math.Max(mx,Math.Abs(Mono[j])); sb.Append((int)(mx*1000)).Append(' '); } return sb.ToString(); }
  // Clip around the tap near `t`: start 4 ms before the first sample above 20% of the
  // tap's peak, `len` s long, raised-cosine fade over the last `fade` s, 2 ms fade in,
  // DC removed, peak scaled to `level`. Returns 16-bit samples.
  public static short[] Clip(double t,double len,double fade,double level){
    int a=(int)((t-0.06)*Rate), z=(int)((t+0.06)*Rate); double pk=0; for(int i=a;i<z;i++) pk=Math.Max(pk,Math.Abs(Mono[i]));
    int on=a; while(on<z && Math.Abs(Mono[on])<pk*0.2) on++; int start=on-(int)(0.004*Rate);
    int n=(int)(len*Rate); double[] s=new double[n]; double mean=0; for(int i=0;i<n;i++){ s[i]=Mono[start+i]; mean+=s[i]; } mean/=n;
    double peak=1e-9; for(int i=0;i<n;i++){ s[i]-=mean; peak=Math.Max(peak,Math.Abs(s[i])); }
    int fi=(int)(0.002*Rate), fo=(int)(fade*Rate);
    for(int i=0;i<fi;i++) s[i]*=(double)i/fi;
    for(int k=0;k<fo;k++){ double x=(double)k/fo; s[n-1-k]*=0.5-0.5*Math.Cos(Math.PI*x); }
    short[] o=new short[n]; double g=level/peak; for(int i=0;i<n;i++) o[i]=(short)Math.Max(-32767,Math.Min(32767,Math.Round(s[i]*g*32767))); return o; }
  public static void WriteWav(string path,short[] s,int rate){ using(var w=new BinaryWriter(File.Create(path))){ w.Write(Encoding.ASCII.GetBytes("RIFF")); w.Write(36+s.Length*2); w.Write(Encoding.ASCII.GetBytes("WAVEfmt ")); w.Write(16); w.Write((short)1); w.Write((short)1); w.Write(rate); w.Write(rate*2); w.Write((short)2); w.Write((short)16); w.Write(Encoding.ASCII.GetBytes("data")); w.Write(s.Length*2); foreach(var v in s) w.Write(v); } }
  public static void WriteHeader(string path,short[] s,int rate,string note){
    var sb=new StringBuilder(); sb.Append("// ").Append(note).Append("\n#pragma once\n#include <cstdint>\n\nnamespace vr::sound {\nconstexpr int kGlassTapRate = ").Append(rate).Append(";\nconstexpr int16_t kGlassTap[] = {\n");
    for(int i=0;i<s.Length;i++){ sb.Append(s[i]); sb.Append(i+1<s.Length?",":""); if(i%16==15) sb.Append("\n"); }
    sb.Append("\n};\n} // namespace vr::sound\n"); File.WriteAllText(path,sb.ToString(),new UTF8Encoding(false)); }
}
