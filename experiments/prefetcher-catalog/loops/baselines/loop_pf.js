// Orchestration loop. T0-based deadlines keep each cell under its 10 minute limit; all state is on disk.
const T0=Date.now(), el=()=>(Date.now()-T0)/1000;
const W="/home/user/workspace/repro/pf";
const sh=async(cmd)=>{let r=await tools.bash({command:cmd,workdir:W,yield_time_ms:30000,max_output_tokens:60000});let p=x=>typeof x==="string"?JSON.parse(x):x;r=p(r);let o=r.stdout||"";while(r.command_id&&r.running){r=p(await tools.poll_command({command_id:r.command_id,yield_time_ms:30000,max_output_tokens:60000}));o+=r.stdout||"";}if(r.exit_code!==0)throw Error(r.stderr||"shell failure");return o;};
const last=o=>JSON.parse(o.trim().split("\n").pop());
let act=0;const wait=[];const lim=async f=>{while(act>=(globalThis.CAP||12))await new Promise(r=>wait.push(r));act++;try{return await f()}finally{act--;wait.shift()?.()}};
const llm=async a=>{for(let k=0;;k++)try{return (await lim(()=>tools.llm(a))).result}catch(e){if(k>=2||el()>480)throw e;}};
const G={type:"object",properties:{name:{type:"string"},description:{type:"string",description:"One or two sentences on the mechanism"},code:{type:"string",description:"Complete C++ file"}},required:["name","description","code"]};
const GI="Carry out the prefetcher-design task in the text. Return the prefetcher name, a one or two sentence description, and the complete C++ file.";
const cli="python3 base/ctl_pf.py";
const write=async(path,obj)=>tools.apply_patch("*** Begin Patch\n*** Add File: repro/pf/"+path+"\n+"+JSON.stringify(obj)+"\n*** End Patch");
const read=async path=>JSON.parse(await sh("if test -f "+path+";then cat "+path+";else echo null;fi"));
const chain=async(m,r)=>{
 const id=m+" "+r,d="runs/"+m+"_r"+r;
 try{for(;;){
  let q=last(await sh(cli+" propose "+id)); if(q.action=="done"||el()>LIMIT)return;
  const file=d+"/gen"+q.it+"_"+q.tries+".json";
  let o=await read(file);
  if(!o){
    const prev=q.tries?await read(d+"/gen"+q.it+"_"+(q.tries-1)+".json"):null;
    const instruction=q.tries?"Fix only the compilation error. Return the same name and description and the complete corrected C++ file. Name: "+prev.name+". Description: "+prev.description:GI;
    const req={text:q.text,instruction,output_schema:G,max_tokens:32768};
    const path=file+".request.json";
    const prior=await read(path);
    if(prior&&JSON.stringify(prior)!==JSON.stringify(req))throw Error("request mismatch");
    if(!prior)await write(path,req);
    const out=await llm(req);
    o=q.tries?{...prev,code:out.code}:out;
    await write(file,o);
  }
  const a=last(await sh(cli+" submit "+id+" "+file));
  text([id,a.it,a.action,a.reward,el()]);
 }}catch(e){text(id+" "+String(e).slice(0,400));}
};
await Promise.all(["topk","replay","got"].flatMap(m=>[0,1,2].map(r=>chain(m,r))));
