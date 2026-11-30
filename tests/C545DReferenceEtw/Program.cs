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
   // Identity sets are private runner files; never print their addresses.
   var sets=new List<HashSet<ulong>>();
   ulong def=0;
   for(int g=1;g<=5;g++){
    string path=Path.Combine(Path.GetDirectoryName(a[0])!,$"ids-{g}.bin");
    var fi=new FileInfo(path);
    if(!fi.Exists||fi.Length<24||fi.Length>24+4096*8)return 3;
    using var br=new BinaryReader(File.OpenRead(path));
    ulong gen=br.ReadUInt64(),heapId=br.ReadUInt64(),n=br.ReadUInt64();
    if(gen!=(ulong)g||heapId==0||n>4096||fi.Length!=24+(long)n*8||(g>1&&heapId!=def))return 3;
    def=heapId;var set=new HashSet<ulong>();
    for(ulong i=0;i<n;i++){ulong id=br.ReadUInt64();if(id==0||!set.Add(id))return 3;}
    sets.Add(set);
   }
   var allIds=new HashSet<ulong>(sets.SelectMany(x=>x));
   // Cross-check with the independently printed exact histogram minus
   // the other-heap count at after_unref. This is a diagnostic comparison,
   // not a requirement that the two observation points be identical.
   var expected=new Dictionary<int,int>();
   var rxExact=new Regex(@"^C545D_HEAP_EXACT,generation=(\d+),phase=settle_2s,size=256,blocks=(\d+)$");
   foreach(string line in File.ReadLines(a[2])){
    var m=rxExact.Match(line);if(!m.Success)continue;
    int g=int.Parse(m.Groups[1].Value);if(g>5)continue;
    if(!expected.TryAdd(g,int.Parse(m.Groups[2].Value)))return 3;
   }
   if(expected.Count!=5)return 3;
   for(int i=0;i<5;i++)if(sets[i].Count>expected[i+1])return 3;
   // Conservative event-touch classification: a ReAlloc touches BOTH
   // identities. Do not infer original ownership or link ambiguous pairs.
   var touches=Enumerable.Range(0,5).Select(_=>new Dictionary<ulong,int>()).ToArray();
   var boundary=Enumerable.Range(0,5).Select(_=>new HashSet<ulong>()).ToArray();
   void Touch(ulong heapId,ulong id,long tick,int bin,int kind){
    if(heapId!=def||!allIds.Contains(id))return;
    if(bin>=0)touches[bin][id]=touches[bin].GetValueOrDefault(id)|kind;
    else for(int i=0;i<5;i++)if(tick>=starts[i]-1&&tick<=ends[i]+1)boundary[i].Add(id);
   }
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
   heap.HeapTraceAlloc+=e=>{if(e.ProcessID!=pid)return;long tick=Tick(e);int i=Bin(tick);Touch(e.HeapHandle,e.AllocAddress,tick,i,e.AllocSize==256?1:8);if(i>=0&&e.AllocSize==256)alloc[i]++;};
   heap.HeapTraceReAlloc+=e=>{if(e.ProcessID!=pid)return;long tick=Tick(e);int i=Bin(tick);Touch(e.HeapHandle,e.OldAllocAddress,tick,i,2);Touch(e.HeapHandle,e.NewAllocAddress,tick,i,2);if(i>=0&&(e.OldAllocSize==256||e.NewAllocSize==256))realloc[i]++;};
   heap.HeapTraceFree+=e=>{if(e.ProcessID!=pid)return;long tick=Tick(e);int i=Bin(tick);Touch(e.HeapHandle,e.FreeAddress,tick,i,4);if(i>=0)freed[i]++;};
   source.Process();
   if(events==0||alloc.Sum()==0)return 3;
   for(int i=0;i<5;i++){
    var prev=i==0?new HashSet<ulong>():sets[i-1];
    var added=sets[i].Except(prev).ToArray();
    var removed=prev.Except(sets[i]).ToArray();
    var common=sets[i].Intersect(prev).ToArray();
    bool Amb(ulong id)=>boundary[i].Contains(id)||(i>0&&boundary[i-1].Contains(id));
    int untouched=common.Count(id=>!Amb(id)&&!touches[i].ContainsKey(id));
    int direct=added.Count(id=>!Amb(id)&&touches[i].GetValueOrDefault(id)==1);
    int noEvents=added.Count(id=>!Amb(id)&&!touches[i].ContainsKey(id));
    int changed=common.Length-untouched;
    Console.WriteLine($"C545D_REFERENCE_IDENTITY_PHASE,generation={i+1},default256={sets[i].Count},all256={expected[i+1]},added={added.Length},removed={removed.Length},common={common.Length},common_no_observed_touch={untouched},common_touched_or_ambiguous={changed},added_alloc256_only={direct},added_no_observed_event={noEvents},added_other_or_ambiguous={added.Length-direct-noEvents},boundary_ids={boundary[i].Count}");
   }
   Console.WriteLine("C545D_REFERENCE_IDENTITY_RESULT,complete=1,checkpoints=5,owner_proven=0,lifetime_proven=0,raw_uploaded=0");
   for(int i=0;i<5;i++)Console.WriteLine($"C545D_REFERENCE_ETW_PHASE,generation={i+1},alloc_request256={alloc[i]},realloc_touch256={realloc[i]},all_size_free={freed[i]}");
   Console.WriteLine($"C545D_REFERENCE_ETW_RESULT,complete=1,events={events},scan_ambiguous={ambiguous},after_last_scan={after},owner_proven=0,lifetime_proven=0,raw_uploaded=0");
   return 0;
  }catch{Console.WriteLine("C545D_REFERENCE_ETW_GAP,reason=reader_failed,raw_uploaded=0");return 3;}
 }
}