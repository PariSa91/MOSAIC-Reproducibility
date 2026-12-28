// MOSAIC V3 (method v3) loop for L1D prefetchers: loop_v3.js (v3_n3 path) with prompt strings ported (PORT_NOTES.md) and the
// call cache of loop_v4.js / loop_v5.js (every model response is written to runs/v3_r<k>/calls/<it>_<tag>.json before it is used,
// so a cell boundary resumes from cache and never regenerates a call). Needs LIMIT and REPS (globalThis) in the cell.
const T0=Date.now(), el=()=>(Date.now()-T0)/1000;
const W="/home/user/workspace/repro/pf";
const sh=async(command)=>{
 let r=await tools.bash({command,workdir:W,yield_time_ms:5000,max_output_tokens:60000});
 let out=r.stdout||"",err=r.stderr||"";
 while(r.running&&r.command_id){
   if(el()>560)throw Error("command continuing across cell boundary: "+r.command_id);
   r=await tools.poll_command({command_id:r.command_id,yield_time_ms:5000,max_output_tokens:60000});
   out+=r.stdout||"";err+=r.stderr||"";
 }
 if(r.exit_code!==0)throw Error(err||"shell error");
 return out;
};
const last=o=>JSON.parse(o.trim().split("\n").pop());
const G={type:"object",properties:{name:{type:"string"},description:{type:"string",description:"One or two sentences on the mechanism"},code:{type:"string",description:"Complete C++ file"}},required:["name","description","code"]};
const M={type:"object",properties:Object.fromEntries(["PRINCIPLES","DONTS","KNOBS","OPEN_Q"].map(k=>[k,{type:"array",items:{type:"string"}}])),required:["PRINCIPLES","DONTS","KNOBS","OPEN_Q"]};
const R=JSON.parse(await sh("cat reviewer_pf.json"));
const strip=c=>c.replace(/\/\*[\s\S]*?\*\//g," ").replace(/\/\/[^\n]*/g," ").replace(/\n\s*\n+/g,"\n");
const PRI="PRIOR WORK\n"+R.prior.map(p=>`- ${p[0]} (${p[1]}): ${p[2]}`).join("\n");
const review=(code,llm_)=>llm_({text:PRI+"\n\nCODE (comments removed)\n"+strip(code),instruction:R.instruction,output_schema:R.schema,max_tokens:16384});
const GI="Carry out the prefetcher-design task in the text. Return the prefetcher name, a one or two sentence description, and the complete C++ file.";
const CARDS={type:"object",properties:{ideas:{type:"array",items:{type:"object",properties:{title:{type:"string"},observation:{type:"string",description:"The program or memory behaviour that existing prefetchers ignore"},signal:{type:"string"},objective:{type:"string",description:"What the prefetcher optimises"},mechanism:{type:"string",description:"State, update rules and prefetch rule, concrete enough to implement in 32 KiB"},why_not_prior:{type:"string",description:"Why the closest listed work cannot express this"}},required:["title","observation","signal","objective","mechanism","why_not_prior"]}}},required:["ideas"]};
const SC={type:"object",properties:{scores:{type:"array",items:{type:"object",properties:{index:{type:"number"},nearest_prior:{type:"string"},overlap_nearest:{type:"number"},novelty:{type:"number"},implementable:{type:"boolean"},reason:{type:"string"}},required:["index","nearest_prior","overlap_nearest","novelty","implementable","reason"]}}},required:["scores"]};
const II="Work only on the IDEA for the next prefetcher; do not write code. Propose exactly five prefetcher ideas that differ from each other, from every listed prior work and from every idea already built. At least three of the five must not use a per-PC stride, a next-line or stream rule, or a delta-history lookup as the deciding signal. Start each from a behaviour the listed works ignore and derive signal, objective and prefetch rule from it. Each must be implementable with the simulator interface, must change which lines are prefetched often, and should plausibly keep performance at or above IP-stride. A combination of listed works is not acceptable. If the task is a crossover, keep the working principle of both parents but unite them under one new objective.";
const ideate=async(q,call)=>{const ctx=q.text+"\n\n"+PRI+"\n\nIDEAS ALREADY BUILT IN THIS SEARCH\n"+q.tried;
 const c=await call({text:ctx,instruction:II,output_schema:CARDS,max_tokens:16384});
 const s=await call({text:PRI+"\n\nIDEAS ALREADY BUILT (count as prior work)\n"+q.tried+"\n\nIDEAS TO REVIEW\n"+c.ideas.map((x,i)=>`[${i}] ${JSON.stringify({...x,why_not_prior:undefined,title:undefined})}`).join("\n\n"),instruction:"Score each idea separately. Here the input is a short description instead of code. "+R.instruction,output_schema:SC,max_tokens:16384});
 const b=s.scores.filter(x=>c.ideas[x.index]).sort((x,y)=>((y.novelty-1)/4-y.overlap_nearest+(y.implementable?0:-1))-((x.novelty-1)/4-x.overlap_nearest+(x.implementable?0:-1)))[0];
 return {...c.ideas[b.index],review:b,all:s.scores.map(x=>[x.novelty,x.overlap_nearest])};};
const cardNote=c=>"\n\nIDEA TO BUILD (chosen by review; this replaces the parent's deciding rule wherever they conflict)\n"+["title","observation","signal","objective","mechanism"].map(k=>k+": "+c[k]).join("\n")+"\nREVIEWER REMARK: "+c.review.reason+"\nImplement this idea faithfully. The new signal must decide what is prefetched on most loads; do not fall back to a per-PC stride or a next-line rule as the main rule.";
const KEEP="\n\nTHIS STEP: keep the parent's core idea, the signal and objective the reviewer credited, as the main rule for choosing prefetches. Find why it loses performance and fix that: how the signal is measured, when it is trusted, how fast it adapts, what happens for loads it knows nothing about. Known techniques may support the idea but must not replace it. The robust coverage score must rise: fix the phases, and the accuracy, lateness or useless-fill problems, where the verifier shows losses against IP-stride.";
const write=async(p,o)=>tools.write({file_path:W+"/"+p,content:JSON.stringify(o)+"\n"});
const cached=async p=>{const s=await sh("if test -s "+p+"; then cat "+p+"; fi");return s.trim()?JSON.parse(s):null;};
const cli="ITERS="+(globalThis.ITERS||25)+" python3 ctl_pf_v3.py ";
const chain=async r=>{
 const id="v3 "+r,d="runs/v3_r"+r;
 try{while(el()<LIMIT){
  const q=last(await sh(cli+"propose "+id));if(q.action==="done"){text([id,"done"]);return;}
  const num=String(q.it).padStart(3,"0");
  const call=async(a,tag=null)=>{
   tag=tag||(a.output_schema===M?"memory":a.output_schema===CARDS?"idea":a.output_schema===SC?"idea_score":a.output_schema===G?"generate":"review");
   const file=d+"/calls/"+num+"_"+tag;
   const old=await cached(file+".json");if(old)return old;
   for(let i=0;;i++){
    if(el()>LIMIT)throw Error("cell boundary");
    let obj;
    try{obj=(await tools.llm(a)).result;}
    catch(e){await write(file+".failed"+Date.now()+".json",{error:String(e).slice(0,500)});if(i>=2)throw e;await new Promise(r=>setTimeout(r,2000));continue;}
    await write(file+".json",obj);return obj;
   }
  };
  if(q.action==="memory"){
   await call({text:q.text,instruction:"Distill at most one new short lesson per field from this result: PRINCIPLES (what seems to work and why), DONTS (what to avoid), KNOBS (mechanism family or parameter tried), OPEN_Q (untested direction worth trying). Do not repeat entries already in memory. Empty arrays are allowed.",output_schema:M,max_tokens:16384});
   await sh(cli+"memory "+id+" "+d+"/calls/"+num+"_memory.json");continue;
  }
  const j=q.tries||0,file=d+"/gen"+q.it+"_"+j+".json";
  let o=await cached(file);
  if(!o){
   if(q.action==="repair"){
    const prior=await cached(d+"/gen"+q.it+"_"+(j-1)+".json");
    const fixed=await call({text:q.text,instruction:"Fix only the compilation error. Return the same name and description and the complete corrected C++ file. Name: "+prior.name+". Description: "+prior.description,output_schema:G,max_tokens:32768},"repair"+j);
    o={...prior,code:fixed.code};
   }else{
    let card=null,t=q.text;
    if(q.kind!=="exploit"||q.stall){card=await ideate(q,call);t+=cardNote(card);}else t+=KEEP;
    o=await call({text:t,instruction:GI,output_schema:G,max_tokens:32768});
    o.card=card;
    o.rv=await review(o.code,call);
   }
   await write(file,o);
  }
  const rvf=d+"/rv"+q.it+".json"; if(!(await cached(rvf)))await write(rvf,o.rv);
  if(el()>LIMIT+40)return;
  const response=last(await sh(cli+"submit "+id+" "+file+" "+rvf));text([id,q.it,response.action,response.R,response.inert,Math.round(el())]);
 }}catch(e){text([id,String(e).slice(0,500)]);}
};
await Promise.all((globalThis.REPS||["0"]).map(chain));
