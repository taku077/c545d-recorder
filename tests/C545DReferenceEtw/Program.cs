using Microsoft.Diagnostics.Tracing;
using Microsoft.Diagnostics.Tracing.Parsers.Kernel;
using System.Text.RegularExpressions;
internal static class Program {
#pragma warning disable CS0618
 static long Tick(TraceEvent e)=>e.TimeStampQPC;
#pragma warning restore CS0618
 static int Main(string[] a){
  try{
   if(a.Length!=3||Environment.GetEnvironmentVariable("GITHUB_ACTIONS")!="true"||Environment.GetEnvironmentVariable("RUNNER_ENVIRONMENT")!="github-hosted")return 3;
   string root=Path.GetFullPath(Environment.GetEnvironmentVariable("RUNNER_TEMP")!)+Path.DirectorySeparatorChar;
   foreach(string p in new[]{a[0],a[2]})if(!Path.GetFullPath(p).StartsWith(root,StringComparison.OrdinalIgnoreCase))return 3;
   int pid=int.Parse(a[1]); if(pid<=0)return 3;
   var ends=new List<long>();var starts=new List<long>();
   var rx=new Regex(@"^C545D_HEAP_QPC,generation=(\d+),phase=settle_2s,begin=(\d+),end=(\d+),freq=(\d+)$");
   foreach(string line in File.ReadLines(a[2])){
    var m=rx.Match(line);if(!m.Success)continue;
    int g=int.Parse(m.Groups[1].Value);if(g>5)continue;
    long begin=long.Parse(m.Groups[2].Value),end=long.Parse(m.Groups[3].Value);
    if(g!=ends.Count+1||end<begin||begin<=0||(ends.Count>0&&begin<=ends[^1])||long.Parse(m.Groups[4].Value)!=System.Diagnostics.Stopwatch.Frequency)return 3;
    starts.Add(begin);ends.Add(end);
   }
   if(ends.Count!=5)return 3;
   var alloc=new long[5];var realloc=new long[5];var freed=new long[5];
   long events=0,ambiguous=0,after=0;
   int Bin(long tick){
    if(++events>10000000)throw new InvalidDataException();
    for(int i=0;i<5;i++){
     if(tick<starts[i]-1)return i;
     if(tick<=ends[i]+1){ambiguous++;return -1;}
    }
    after++;return -1;
   }
   using var source=new ETWTraceEventSource(a[0]);
   var heap=new HeapTraceProviderTraceEventParser(source);
   heap.HeapTraceAlloc+=e=>{if(e.ProcessID!=pid)return;int i=Bin(Tick(e));if(i>=0&&e.AllocSize==256)alloc[i]++;};
   heap.HeapTraceReAlloc+=e=>{if(e.ProcessID!=pid)return;int i=Bin(Tick(e));if(i>=0&&(e.OldAllocSize==256||e.NewAllocSize==256))realloc[i]++;};
   heap.HeapTraceFree+=e=>{if(e.ProcessID!=pid)return;int i=Bin(Tick(e));if(i>=0)freed[i]++;};
   source.Process();
   if(events==0||alloc.Sum()==0)return 3;
   for(int i=0;i<5;i++)Console.WriteLine($"C545D_REFERENCE_ETW_PHASE,generation={i+1},alloc_request256={alloc[i]},realloc_touch256={realloc[i]},all_size_free={freed[i]}");
   Console.WriteLine($"C545D_REFERENCE_ETW_RESULT,complete=1,events={events},scan_ambiguous={ambiguous},after_last_scan={after},owner_proven=0,lifetime_proven=0,raw_uploaded=0");
   return 0;
  }catch{Console.WriteLine("C545D_REFERENCE_ETW_GAP,reason=reader_failed,raw_uploaded=0");return 3;}
 }
}