// Frozen scoring panel and family classifier for prefetchers. Blind: comment-stripped code only.
// Run inside exec:  const src=JSON.parse(await tools.bash({command:"cat .../panel_pf_cell.js"})).stdout; await (new (Object.getPrototypeOf(async function(){}).constructor)(src))();
const T0=Date.now(), el=()=>(Date.now()-T0)/1000, LIMIT=globalThis.LIMIT||500, W="/home/user/workspace/repro/pf";
const sh=async(cmd)=>{let r=await tools.bash({command:cmd,workdir:W,yield_time_ms:30000,max_output_tokens:60000});let p=x=>typeof x==="string"?JSON.parse(x):x;r=p(r);let o=r.stdout||"";while(r.command_id&&r.running){r=p(await tools.poll_command({command_id:r.command_id,yield_time_ms:30000,max_output_tokens:60000}));o+=r.stdout||"";}return o;};
const llm=async a=>{for(let k=0;;k++)try{return (await tools.llm(a)).result}catch(e){if(k>=2||el()>LIMIT)throw e;await new Promise(r=>setTimeout(r,1500));}};
const R=JSON.parse(await sh("cat reviewer_pf.json")), FAM=await sh("cat FAMILIES.md");
const strip=c=>c.replace(/\/\*[\s\S]*?\*\//g," ").replace(/\/\/[^\n]*/g," ").replace(/\n\s*\n+/g,"\n");
const PRI="PRIOR WORK\n"+R.prior.map(p=>`- ${p[0]} (${p[1]}): ${p[2]}`).join("\n");
const FS={type:"object",properties:{family:{type:"string",description:"Exactly one family label from the list, or other:<three words>"},deciding_rule:{type:"string",description:"One sentence: what decides which lines are prefetched"},timing_aware:{type:"boolean"},uses_fill:{type:"boolean"},level_choice:{type:"boolean"}},required:["family","deciding_rule","timing_aware","uses_fill","level_choice"]};
const one=async src=>{const code=strip(await sh("cat "+src));
 const A=()=>llm({text:PRI+"\n\nCODE (comments removed)\n"+code,instruction:R.instruction,output_schema:R.schema,max_tokens:16384});
 const [a,b,c,f]=await Promise.all([A(),A(),llm({text:"CODE (comments removed)\n"+code,instruction:R.open_instruction,output_schema:R.open_schema,max_tokens:16384}),
  llm({text:FAM+"\n\nCODE (comments removed)\n"+code,instruction:"Classify this L1D data prefetcher with the family list in the text. Judge the code, not names.",output_schema:FS,max_tokens:16384})]);
 const mx=v=>Math.max(...v.map(Number)),mean=v=>v.reduce((x,y)=>x+y,0)/v.length;
 return {src,canon:mean([a,b].map(r=>mx([r.overlap_NextLine,r.overlap_Stride,r.overlap_Berti])).concat(mx([c.shared_NextLine,c.shared_Stride,c.shared_Berti]))),
  near:mean([+a.overlap_nearest,+b.overlap_nearest,+c.shared_closest]),nov:mean([+a.novelty,+b.novelty,+c.novelty]),fam:f,raw:[a,b,c]};};
const todo=(await sh("python3 panel_todo_pf.py")).trim().split("\n").filter(Boolean);text("to score "+todo.length);
let i=0,n=0;await Promise.all(Array.from({length:globalThis.NW||10},async()=>{while(i<todo.length&&el()<LIMIT){const s=todo[i++];
 try{const r=await one(s);await tools.write({file_path:W+"/"+s.replace(/\.cc$/,".panel.json"),content:JSON.stringify(r)});n++;}catch(e){text(s+" "+String(e).slice(0,120));}}}));text("scored "+n+" in "+Math.round(el())+" s");
