"""Sample WDDM 3D engines for the private test child only."""
import ctypes as c, csv, time
pd=c.WinDLL('pdh')
DWORD=c.c_uint32
HANDLE=c.c_void_p
class Value(c.Structure):
    _fields_=[('status',DWORD),('value',c.c_double)]
class Item(c.Structure):
    _fields_=[('name',c.c_wchar_p),('val',Value)]
class Engine:
    def __init__(self,p,pid):
        self.prefix=f'pid_{pid}_'
        self.q=HANDLE()
        self.ctr=HANDLE()
        self.f=p.open('w',newline='')
        self.w=csv.writer(self.f)
        self.w.writerow(['epoch_ms','elapsed_s','gd3d_pct','engines'])
        assert not pd.PdhOpenQueryW(None,0,c.byref(self.q))
        assert not pd.PdhAddCounterW(self.q,r'\GPU Engine(*)\Utilization Percentage',0,c.byref(self.ctr))
        pd.PdhCollectQueryData(self.q)
        self.last=time.perf_counter()
    def sample(self):
        if pd.PdhCollectQueryData(self.q):return
        stamp=time.time_ns()//1000000
        now=time.perf_counter()
        elapsed=now-self.last
        self.last=now
        size,n=DWORD(),DWORD()
        pd.PdhGetFormattedCounterArrayW(self.ctr,0x200,c.byref(size),c.byref(n),None)
        if not size.value:return
        buffer=c.create_string_buffer(size.value)
        if pd.PdhGetFormattedCounterArrayW(self.ctr,0x200,c.byref(size),c.byref(n),buffer):return
        data=c.cast(buffer,c.POINTER(Item))
        vals=[v.val.value for i in range(n.value) if (v:=data[i]).name.startswith(self.prefix)
              and 'engtype_3D' in v.name and v.val.status in (0,1)]
        if vals:
            self.w.writerow([stamp,elapsed,max(vals),len(vals)])
            self.f.flush()
    def close(self):
        pd.PdhCloseQuery(self.q)
        self.f.close()
