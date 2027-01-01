import math, os
# resampler 8000 -> 6400: low pass at 32 kHz, 64 taps, 16 a phase
N=64; fc=2900/32000
h=[2*fc*(1 if (n-31.5)==0 else math.sin(2*math.pi*fc*(n-31.5))/(2*math.pi*fc*(n-31.5)))*(0.54-0.46*math.cos(2*math.pi*n/(N-1))) for n in range(N)]
g=4/sum(h)
win=[round(32767*math.sin(math.pi*i/2048)**2) for i in range(1025)]
sine=[round(32767*math.sin(2*math.pi*i/2048)) for i in range(513)]
lg=[round(256*math.log2(1+i/64)) for i in range(65)]
def a(n,v,t='int16_t'): return 'static const %s %s[%d] = {%s};\n'%(t,n,len(v),','.join(map(str,v)))
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..','src','services','ft8_tables.h'),'w').write(a('RS_TAPS',[round(32767*x*g/1) if abs(x*g)<1 else 32767 for x in h])+a('WIN',win)+a('SINE',sine)+a('LOG2F',lg))
