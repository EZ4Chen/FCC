import {locale,tr} from './locale.js'
const names={
  'agricultural-science-pack':tr('农业科技包','Agricultural science pack'),
  'metallurgic-science-pack':tr('冶金科技包','Metallurgic science pack'),
  'electromagnetic-science-pack':tr('电磁科技包','Electromagnetic science pack'),
  'cryogenic-science-pack':tr('低温科技包','Cryogenic science pack'),
  'promethium-science-pack':tr('钷素科技包','Promethium science pack'),
  'uranium-235':tr('铀 235','Uranium-235'),'uranium-ore':tr('铀矿石','Uranium ore'),
  'uranium-processing':tr('铀矿处理','Uranium processing'),
  'kovarex-enrichment-process':tr('铀增殖处理','Kovarex enrichment process'),
  'centrifuge':tr('离心机','Centrifuge'),'steam-turbine':tr('汽轮机','Steam turbine'),
  'iron-bacteria':tr('铁细菌','Iron bacteria'),'copper-bacteria':tr('铜细菌','Copper bacteria'),
  'nutrients':tr('营养素','Nutrients'),'spoilage':tr('腐烂物','Spoilage'),
  'nutrients-from-spoilage':tr('腐烂物制作营养素','Nutrients from spoilage'),
  'biochamber':tr('生物室','Biochamber'),'turbo-underground-belt':tr('超速地下传送带','Turbo underground belt'),
  'aquilo':tr('玄冥星','Aquilo'),
  'lab':tr('研究中心','Lab'),'biolab':tr('生物研究中心','Biolab'),
  'impostor-electricity':tr('蒸汽发电','Steam power'),'custom-electric-power':tr('发电功率','Power output'),'steam-engine':tr('蒸汽机','Steam engine'),'boiler':tr('锅炉','Boiler'),
  'custom-silo-part':tr('井内火箭组件','Rocket parts in silo'),'custom-silo-rocket':tr('井内整箭','Ready rockets'),
  'iron-plate':tr('铁板','Iron plate'),'iron-ore':tr('铁矿石','Iron ore'),'steel-plate':tr('钢材','Steel plate'),'copper-plate':tr('铜板','Copper plate'),'copper-ore':tr('铜矿石','Copper ore'),'iron-gear-wheel':tr('铁齿轮','Iron gear wheel'),
  'iron-stick':tr('铁棒','Iron stick'),'copper-cable':tr('铜线','Copper cable'),'coal':tr('煤','Coal'),'stone':tr('石矿','Stone'),'stone-brick':tr('石砖','Stone brick'),'transport-belt':tr('传送带','Transport belt'),
  'fast-transport-belt':tr('高速传送带','Fast transport belt'),'express-transport-belt':tr('极速传送带','Express transport belt'),'turbo-transport-belt':tr('超速传送带','Turbo transport belt'),
  'splitter':tr('分流器','Splitter'),'fast-splitter':tr('高速分流器','Fast splitter'),'express-splitter':tr('极速分流器','Express splitter'),'turbo-splitter':tr('超速分流器','Turbo splitter'),
  'underground-belt':tr('地下传送带','Underground belt'),'fast-underground-belt':tr('高速地下传送带','Fast underground belt'),'express-underground-belt':tr('极速地下传送带','Express underground belt'),
  'inserter':tr('机械臂','Inserters'),'fast-inserter':tr('快速机械臂','Fast inserter'),'burner-inserter':tr('热能机械臂','Burner inserter'),'long-handed-inserter':tr('长臂机械臂','Long-handed inserter'),
  'bulk-inserter':tr('集装机械臂','Bulk inserter'),'stack-inserter':tr('堆叠机械臂','Stack inserter'),'electronic-circuit':tr('电子电路','Electronic circuit'),'advanced-circuit':tr('高级电路','Advanced circuit'),
  'processing-unit':tr('处理器','Processing unit'),'small-electric-pole':tr('小型电线杆','Small electric pole'),'medium-electric-pole':tr('中型电线杆','Medium electric pole'),'big-electric-pole':tr('大型电线杆','Big electric pole'),
  'substation':tr('变电站','Substation'),'constant-combinator':tr('常量运算器','Constant combinator'),'arithmetic-combinator':tr('算术运算器','Arithmetic combinator'),'decider-combinator':tr('判断运算器','Decider combinator'),'pump':tr('泵','Pump'),'roboport':tr('机器人指令平台','Roboport'),'iron-chest':tr('铁箱','Iron chest'),'steel-chest':tr('钢箱','Steel chest'),
  'normal':tr('普通','Normal'),'uncommon':tr('精良','Uncommon'),'rare':tr('稀有','Rare'),'epic':tr('史诗','Epic'),'legendary':tr('传说','Legendary'),
  'wooden-chest':tr('木箱','Wooden chest'),'requester-chest':tr('申请箱','Requester chest'),'storage-tank':tr('储罐','Storage tank'),
  'pipe':tr('管道','Pipe'),'pipe-to-ground':tr('地下管道','Pipes to ground'),'passive-provider-chest':tr('被动供货箱','Passive provider chest'),'chemical-plant':tr('化工厂','Chemical plant'),
  'assembling-machine-1':tr('组装机 1 型','Assembling machine 1'),'assembling-machine-2':tr('组装机 2 型','Assembling machine 2'),'assembling-machine-3':tr('组装机 3 型','Assembling machine 3'),
  'steel-furnace':tr('钢炉','Steel furnace'),'electric-furnace':tr('电炉','Electric furnace'),'stone-furnace':tr('石炉','Stone furnace'),'foundry':tr('铸造厂','Foundry'),'oil-refinery':tr('炼油厂','Oil refinery'),
  'advanced-oil-processing':tr('高等原油处理','Advanced oil processing'),'heavy-oil-cracking':tr('重油裂解','Heavy oil cracking'),'light-oil-cracking':tr('轻油裂解','Light oil cracking'),
  'crude-oil':tr('原油','Crude oil'),'water':tr('水','Water'),'heavy-oil':tr('重油','Heavy oil'),'light-oil':tr('轻油','Light oil'),'petroleum-gas':tr('石油气','Petroleum gas'),'steam':tr('蒸汽','Steam'),
  'sulfuric-acid':tr('硫酸','Sulfuric acid'),'sulfur':tr('硫','Sulfur'),'plastic-bar':tr('塑料','Plastic bar'),'lubricant':tr('润滑油','Lubricant'),'concrete':tr('混凝土','Concrete'),
  'automation-science-pack':tr('自动化科技包','Automation science pack'),'logistic-science-pack':tr('物流科技包','Logistic science pack'),'military-science-pack':tr('军备科技包','Military science pack'),
  'chemical-science-pack':tr('化工科技包','Chemical science pack'),'production-science-pack':tr('生产科技包','Production science pack'),'utility-science-pack':tr('效能科技包','Utility science pack'),
  'space-science-pack':tr('太空科技包','Space science pack'),'molten-iron':tr('铁水','Molten iron'),'molten-copper':tr('铜水','Molten copper'),'wood':tr('木材','Wood'),'uranium-238':tr('铀 238','Uranium-238'),
  'kr-chlorine':tr('氯气','Chlorine'),'kr-biomass':tr('生物质','Biomass'),'kr-oxygen':tr('氧气','Oxygen'),'kr-hydrogen':tr('氢气','Hydrogen'),'kr-mineral-water':tr('矿物质水','Mineral water'),
  'kr-lithium':tr('锂','Lithium'),'kr-lithium-chloride':tr('氯化锂','Lithium chloride'),'kr-hydrogen-chloride':tr('氯化氢','Hydrogen chloride'),'kr-bio-lab':tr('生物实验室','Bio lab'),
  'kr-imersium-plate':tr('紫晶板','Imersium plate'),'kr-rare-metals':tr('稀有金属','Rare metals'),'kr-blank-tech-card':tr('空白科技卡','Blank tech card'),'kr-basic-tech-card':tr('基础科技卡','Basic tech card'),
  'kr-advanced-tech-card':tr('高级科技卡','Advanced tech card'),'kr-matter-tech-card':tr('物质科技卡','Matter tech card'),'kr-space-research-data':tr('太空研究数据','Space research data'),
  'kr-biter-research-data':tr('虫群研究数据','Biter research data'),'kr-matter-research-data':tr('物质研究数据','Matter research data'),'kr-steel-pipe':tr('钢制管道','Steel pipe'),
  'kr-steel-pipe-to-ground':tr('钢制地下管道','Steel pipe to ground'),'kr-advanced-transport-belt':tr('高级传送带','Advanced transport belt'),'kr-superior-transport-belt':tr('超级传送带','Superior transport belt'),
  nauvis:tr('新地星','Nauvis'),vulcanus:tr('火神星','Vulcanus'),fulgora:tr('雷神星','Fulgora'),gleba:tr('句芒星','Gleba')
}
export const sides={left:tr('左','Left'),right:tr('右','Right'),top:tr('上','Top'),bottom:tr('下','Bottom')}
export function label(name){
  if(Object.hasOwn(names,name))return names[name]
  const fluid=/^(.+)\|(-?\d+(?:\.\d+)?(?:e[+-]?\d+)?)$/i.exec(name)
  if(fluid)return label(fluid[1])+' '+fmt(+fluid[2])+' °C'
  const module=/^(speed|productivity|efficiency|quality)-module(?:-([23]))?$/.exec(name)
  if(module){
    const type={speed:tr('速度','Speed'),productivity:tr('产能','Productivity'),efficiency:tr('节能','Efficiency'),quality:tr('品质','Quality')}
    return type[module[1]]+tr('插件',' module')+(module[2]?' '+module[2]:'')
  }
  if(String(name).startsWith('impostor-boil-'))return tr('锅炉产汽','Steam production')
  if(String(name).startsWith('impostor-research-'))return tr('科技研究','Research')
  const match=/^custom-research-(\d+)$/.exec(name)
  return match?tr('研究点（基础周期 ','Research points (base cycle ')+fmt(+match[1]/60)+tr(' 秒）',' s)'):String(name)
}
const numbers=new Intl.NumberFormat(locale,{maximumFractionDigits:4})
export const fmt=n=>numbers.format(n)
const palette={machine:'#56cdb7',beacon:'#d9a2ff',belt:'#ecc265',splitter:'#ff87a5',tunnel:'#b39df5',arm:'#f59e64',
  pipe:'#74bef8','pipe-to-ground':'#a4d6ff',tank:'#64b1da',pump:'#73bafd',pole:'#dbebf3',roboport:'#ffd575',chest:'#fc8181',signal:'#bfa5ff'}
const angle=d=>d*Math.PI/8
const cap=(x,lo,hi)=>Math.min(hi,Math.max(lo,x))
export const rate=(q,k)=>k==='custom-electric-power'?fmt(q/1e6)+' MW':fmt(q)+(k?.startsWith('custom-research-')?tr(' 点/s',' pts/s'):'/s')
const textStyle='"Segoe UI","Microsoft YaHei UI",sans-serif'
const noKey=()=>new Set()
function nodesOf(p){
  const nodes=[],steps=p.steps
  const card=(kind,name,title,info,x,y,ins,outs,detail)=>{
    const node={kind,name,title,info,x,y,ins,outs,detail,w:222,h:116}
    nodes.push(node)
    return node
  }
  // This is a dependency view. A shared source represents possible supply,
  // never a claim about a shipment selected by the physical optimizer.
  const rows=Math.max(1,Math.ceil(Math.sqrt(steps.length*1.35))),cols=Math.ceil(steps.length/rows)
  const feeds=Object.entries(p.supplies),targets=Object.entries({...p.targets,...p.objectives})
  const sceneW=322*(cols+1)+222
  const stepsH=(Math.min(steps.length,rows)-1)*204+116
  const sceneH=Math.max(stepsH,(Math.max(feeds.length,targets.length)-1)*146+116)
  // Give each outside material its own selectable endpoint and rate. Large
  // plans can have more terminals than steps in any single column.
  function terminal(src,list){
    const pitch=Math.min(204,(sceneH-116)/Math.max(1,list.length-1))
    const top=(sceneH-116-(list.length-1)*pitch)/2
    for(const [i,[key,v]] of list.entries()){
      const flow=rate(src?v.supply:v,key)
      const extra=p.surplus?.[key]||0
      const role=src?tr('外部原料','External input'):extra===0?tr('目标输出','Target output'):extra===v?tr('副产物','Byproduct'):tr('目标与副产物','Target and byproduct')
      card(src?'input':'output',role,label(key),flow,
        src?0:sceneW-222,top+i*pitch,src?[]:[key],src?[key]:[],flow)
    }
  }
  terminal(true,feeds)
  steps.forEach((m,i)=>{
    const x=Math.floor(i/rows),y=i%rows
    const feed=m.ports.filter(v=>v.side==='in'),products=m.ports.filter(v=>v.side==='out')
    if(m.fuel)feed.push(m.fuel)
    if(m.service)products.push({net:m.service.key,amount:m.service.amount})
    const notes=[label(m.machine)+' × '+m.count+' · '+fmt(m.crafts)+tr(' 次/s',' crafts/s')]
    for(const v of feed)notes.push(tr('取用 ','Consumes ')+label(v.net)+'  '+rate(v.amount*m.crafts))
    for(const v of products)notes.push(tr('产出 ','Produces ')+label(v.net)+'  '+rate(v.amount*m.crafts,v.net))
    for(const v of m.upgrades)notes.push(label(v.name)+' × '+v.count+' · '+v.quality)
    card('step',tr('工序 ','Step ')+String(m.ordinal).padStart(2,'0'),label(m.recipe),label(m.machine)+'  × '+m.count,
      (x+1)*322,(sceneH-stepsH)/2+y*204,feed.map(v=>v.net),products.map(v=>v.net),notes.join('\n'))
  })
  terminal(false,targets)
  const links=[],lookup=new Map()
  for(const n of nodes)for(const k of n.outs){
    if(!lookup.has(k))lookup.set(k,[])
    lookup.get(k).push(n)
  }
  for(const b of nodes){
    const pairs=new Map()
    for(const k of b.ins)for(const a of lookup.get(k)||[]){
      if(a===b)continue
      if(!pairs.has(a))pairs.set(a,[])
      pairs.get(a).push(k)
    }
    for(const [a,items] of pairs)links.push({a,b,items})
  }
  return {nodes,links,w:sceneW,h:sceneH}
}
export class Board{
  constructor(canvas,hover,legend,fit){
    this.cv=canvas;this.c=canvas.getContext('2d')
    this.hover=hover;this.legend=legend;this.fitLabel=fit
    this.s=1;this.toFit=true
    const coords=e=>{
      const box=canvas.getBoundingClientRect()
      return [e.clientX-box.left,e.clientY-box.top]
    }
    canvas.onwheel=e=>{
      e.preventDefault()
      this.zoom(Math.exp(-e.deltaY*.0016),...coords(e))
    }
    canvas.onpointerdown=e=>{
      if(e.button!==0)return
      canvas.setPointerCapture(e.pointerId)
      this.start=coords(e);this.base=[this.x,this.y]
      hover.hidden=true
    }
    canvas.onpointermove=e=>{
      const [x,y]=coords(e)
      if(this.start){
        this.x=this.base[0]+x-this.start[0];this.y=this.base[1]+y-this.start[1]
        this.toFit=false;this.paint()
      }else this.inspect(x,y)
    }
    canvas.onpointerup=e=>{
      if(!this.start)return
      const [x,y]=coords(e),click=Math.hypot(x-this.start[0],y-this.start[1])<3
      this.start=null
      if(click)this.inspect(x,y,true)
    }
    canvas.onpointercancel=()=>{this.start=null}
    canvas.onpointerleave=()=>{hover.hidden=true}
    canvas.ondblclick=()=>this.fit()
    canvas.onkeydown=e=>{if(e.key==='0')this.fit();if(e.key==='+')this.zoom(1.2);if(e.key==='-')this.zoom(1/1.2)}
    new ResizeObserver(()=>{this.resize()}).observe(canvas)
  }
  resize(){
    this.w=this.cv.clientWidth;this.h=this.cv.clientHeight
    this.ratio=window.devicePixelRatio||1
    this.cv.width=Math.round(this.ratio*this.w);this.cv.height=Math.round(this.ratio*this.h)
    this.toFit?this.fit():this.paint()
  }
  fit(){
    this.toFit=true;this.hover.hidden=true
    if(!this.scene||!this.w)return
    const physical=this.mode==='layout'
    const margin=physical?Math.min(this.w*.17,132):Math.min(48,this.w*.06)
    const paired=this.cv.classList.contains('pairCanvas')
    const top=(paired?26:this.w<640?114:82)+(physical&&this.scene.summary.startup?.length?16:0),bot=paired?28:66
    this.s=this.scale=Math.max(.007,Math.min(physical?68:1.6,(this.w-2*margin)/this.scene.w,(this.h-top-bot)/this.scene.h))
    this.x=(this.w-this.s*this.scene.w)/2;this.y=(this.h-this.s*this.scene.h+top-bot)/2
    if(physical&&this.item==='@startup'){
      const focus=this.scene.entities.filter(v=>v.keys.has('@startup'))
      if(focus.length){
        const left=Math.min(...focus.map(v=>v.x-v.w/2)),right=Math.max(...focus.map(v=>v.x+v.w/2))
        const upper=Math.min(...focus.map(v=>v.y-v.h/2)),lower=Math.max(...focus.map(v=>v.y+v.h/2))
        this.s=Math.max(this.scale,Math.min(40,(this.w-2*margin)/(right-left+8),(this.h-top-bot)/(lower-upper+4)))
        this.x=(this.w-this.s*(left+right))/2
        this.y=(this.h-this.s*(upper+lower)+top-bot)/2
      }
    }
    this.paint()
  }
  zoom(f,x=this.w/2,y=this.h/2){
    if(!this.scene)return
    const next=cap(this.s*f,this.scale*.25,Math.max(this.scale*6,this.mode==='layout'?88:2))
    this.x=x-(x-this.x)*next/this.s;this.y=y-(y-this.y)*next/this.s
    this.s=next;this.toFit=false;this.hover.hidden=true;this.paint()
  }
  key(items){
    this.legend.replaceChildren(...items.map(([color,txt])=>{
      const item=document.createElement('span'),mark=document.createElement('i')
      mark.style.background=color;item.append(mark,txt)
      return item
    }))
  }
  graph(p){
    this.mode='graph';this.plan=p;this.focus=null
    this.scene=nodesOf(p)
    this.key([['#83c8f8',tr('外部供料','External supply')],['#6ee1c1',tr('生产工序','Production steps')],['#ffcf7b',tr('外部输出','External output')],['#6e92a6',tr('可能的供需关系','Possible dependencies')]])
    this.fit()
  }
  physical(p,layout,summary){
    this.mode='layout';this.plan=p;this.focus=null
    const l=-Math.floor(layout.width/2),t=-Math.floor(layout.height/2)
    const lookup=new Map(),related=new Map(),hit=new Map(),machine=new Map(layout.ir.modules.map(v=>[v.id,v]))
    for(const group of Object.values(p.options))for(const d of group){
      lookup.set(d.name,d)
      if(d.tunnel)lookup.set(d.tunnel,{kind:'tunnel',speed:d.speed,size:[1,1]})
      if(d.splitter)lookup.set(d.splitter,{kind:'splitter',speed:d.speed,size:[2,1]})
    }
    const add=(i,k)=>{
      if(!i)return
      if(!related.has(i))related.set(i,noKey())
      related.get(i).add(k)
    }
    for(const path of layout.paths){
      for(const i of path.assets)add(i,path.key)
      if(path.direct){add(path.direct[0],path.key);add(path.direct[1],path.key)}
      for(const [n,,a] of path.taps){add(n,path.key);add(a,path.key)}
    }
    for(const p of summary.ports)add(p.marker_id,p.net??p.item)
    for(const rule of summary.reserves)add(rule.reader,rule.fluid)
    const priming=new Map()
    for(const v of summary.startup||[]){
      for(const key of ['machine','box','arm','indicator','marker','tank','pump','port'])if(v[key]){
        add(v[key],v.material)
        add(v[key],'@startup')
        priming.set(v[key],v)
      }
      if(v.box)lookup.set(layout.entities[v.box-1].name,{kind:'chest',size:[1,1]})
      if(v.pump)lookup.set(layout.entities[v.pump-1].name,{kind:'pump',size:[1,2]})
    }
    const net=summary.startup_network
    if(net){
      lookup.set('roboport',{kind:'roboport',size:[net.side,net.side],radius:net.radius})
      lookup.set(layout.entities[net.provider-1].name,{kind:'chest',size:[1,1]})
      for(const id of [net.provider,net.marker,...net.roboports])add(id,'@startup')
    }
    const towers=new Map()
    for(const m of machine.values())if(m.beacon){
      const b=m.beacon
      towers.set(b.name+'/'+b.quality,{...b,kind:'beacon'})
    }
    const entities=layout.entities.map(e=>{
      const id=e.entity_number,row=layout.machines[id-1],spec=towers.get(e.name+'/'+e.quality)||lookup.get(e.name),m=row&&machine.get(row[0])
      const kind=m?'machine':spec?.kind||'signal'
      let [w,h]=m?.size||spec?.size||(['arithmetic-combinator','decider-combinator'].includes(e.name)?[1,2]:[1,1])
      if(e.direction%8)[w,h]=[h,w]
      const x=e.position.x-l,y=e.position.y-t
      const item={x,y,w,h,id,spec,kind,e,row,m,startup:priming.get(id),keys:related.get(id)||new Set()}
      for(let i=0;i<w;i++)for(let j=0;j<h;j++)hit.set((Math.floor(y-h/2)+j)*layout.width+Math.floor(x-w/2)+i,item)
      return item
    })
    if(summary.beacons){
      const receivers=entities.filter(v=>v.m?.beacon)
      for(const a of entities)if(a.kind==='beacon'){
        a.links=[]
        for(const b of receivers){
          const r=a.spec.radius+(a.w+b.w)/2
          if(Math.abs(a.x-b.x)>=r||Math.abs(a.y-b.y)>=r)continue
          a.links.push(b)
          b.links??=[]
          b.links.push(a)
        }
      }
    }
    this.scene={layout,summary,l,t,entities,hit,w:layout.width,h:layout.height}
    const used=new Set(entities.map(e=>e.kind))
    const marks=Object.entries({machine:tr('生产设备','Machines'),beacon:tr('插件塔','Beacon'),belt:tr('传送带','Transport belt'),splitter:tr('分流器','Splitter'),tunnel:tr('地下带','Underground belt'),arm:tr('机械臂','Inserters'),pipe:tr('管道','Pipe'),'pipe-to-ground':tr('地下管','Pipe to ground'),tank:tr('储罐','Storage tank'),pump:tr('泵','Pump'),chest:tr('箱子','Chest'),roboport:tr('机器人平台','Roboport'),pole:tr('电杆','Pole'),signal:tr('信号','Circuit')}).filter(([k])=>used.has(k)).map(([k,v])=>[palette[k],v])
    if(summary.body_area<summary.area)marks.push(['#70ead0',tr('主体边界','Main boundary')])
    this.key(marks)
    this.fit()
  }
  decorate(power,item){
    const locate=this.mode==='layout'&&this.item!==item&&(this.item==='@startup'||item==='@startup')
    this.power=power;this.item=item
    if(locate)this.fit()
    else this.paint()
  }
  inspect(x,y,select=false){
    if(!this.scene)return
    const px=(x-this.x)/this.s,py=(y-this.y)/this.s
    let info='',picked
    if(this.mode==='graph'){
      picked=this.scene.nodes.find(n=>n.x<=px&&n.y<=py&&px<=n.x+n.w&&py<=n.y+n.h)
      if(picked)info=picked.title+'\n'+picked.detail
    }else if(px>=0&&px<this.scene.w&&py>=0&&py<this.scene.h){
      picked=this.scene.hit.get(Math.floor(py)*this.scene.w+Math.floor(px))
      if(picked){
        const {e,m,row,id,keys}=picked
        const lines=[label(e.name)+'  #'+id]
        if(e.player_description)lines.push(e.player_description)
        if(e.pickup_position)lines.push(tr('取料 (','Pickup (')+e.pickup_position.map(fmt).join(', ')+tr(') → 放料 (',') → Drop (')+e.drop_position.map(fmt).join(', ')+')')
        if(picked.startup&&!e.player_description){
          const v=picked.startup
          lines.push((v.kind==='item'?(v.mode==='request'?tr('启动申请','Startup request'):tr('手动投料','Manual charge'))+' · '+v.count+tr(' 件',' items'):
            tr('一次性注入 · 罐内达到 ','One-time fill · At tank level ')+v.threshold+tr(' 后关泵',' stop pump'))+' · '+label(v.material))
        }
        if(picked.kind==='splitter'){
          if(e.filter)lines.push(tr('筛选 ','Filter ')+label(e.filter.name)+(e.filter.quality?' · '+label(e.filter.quality):''))
          const flow=this.scene.summary.branch_flows.find(v=>v.splitter===id)
          if(flow)lines.push(tr('流入 ','In ')+rate(flow.incoming)+(flow.balanced?tr(' · 均分支路 ',' · Equal split '):tr(' · 优先支路 ',' · Priority '))+rate(flow.rate)+tr(' · 继续 ',' · Onward ')+rate(flow.onward))
        }
        if(picked.kind==='beacon'){
          lines.push(tr('影响 ','Covers ')+picked.links.length+tr(' 台机器 · ',' machines · ')+fmt(picked.spec.watts/1000)+' kW · '+e.quality)
          for(const r of e.items||[])lines.push(label(r.id.name)+' × '+r.items.in_inventory.length+' · '+r.id.quality)
        }
        if(picked.m?.beacon){
          const sample=picked.m.beacon.profile?.find(v=>v.count===picked.links.length)
          lines.push(tr('受 ','Affected by ')+picked.links.length+tr(' 座插件塔影响 · 制造速度 ',' beacons · Crafting speed ')+fmt(sample?.speed??picked.m.speed))
        }
        if(picked.kind==='roboport')lines.push(tr('物流覆盖半径 ','Logistics radius ')+picked.spec.radius+tr(' 格',' tiles'))
        if(picked.kind==='pole')lines.push(tr('覆盖半径 ','Supply radius ')+picked.spec.radius+tr(' · 线长 ',' · Wire reach ')+picked.spec.wire)
        if(picked.kind==='tank'){
          const rule=this.scene.summary.reserves.find(r=>r.reader===id)
          if(rule)lines.push(label(rule.fluid)+' > '+fmt(rule.minimum)+tr(' 时启用关联工序',' enables linked steps'))
        }
        if(m){
          lines.push(label(m.recipe)+' · '+fmt(row[2])+tr(' 次/s',' crafts/s'))
          for(const v of m.upgrades)lines.push(label(v.name)+' × '+v.count+' · '+v.quality)
        }
        if(e.output_priority)lines.push(tr('优先输出 · ','Output priority · ')+sides[e.output_priority]+tr('侧',' side'))
        if(keys.size)lines.push([...keys].map(label).join(tr('、',', ')))
        lines.push(tr('位置  ','Position  ')+e.position.x+' , '+e.position.y)
        info=lines.join('\n')
      }
    }
    if(select){this.focus=this.focus===picked?null:picked;this.paint()}
    const hover=this.hover
    hover.hidden=!info
    if(info){
      hover.textContent=info
      hover.style.left=cap(x+15,4,this.w-hover.offsetWidth-5)+'px'
      hover.style.top=cap(y+15,4,this.h-hover.offsetHeight-5)+'px'
    }
  }
  rect(x,y,w,h,fill,r=0,edge=null,size=1){
    const c=this.c
    c.beginPath();c.roundRect(x,y,w,h,r)
    if(fill){c.fillStyle=fill;c.fill()}
    if(edge){c.strokeStyle=edge;c.lineWidth=size;c.stroke()}
  }
  line(points,color,size=1,dash=[]){
    const c=this.c
    c.strokeStyle=color;c.lineCap='round';c.lineJoin='round';c.setLineDash(dash)
    c.lineWidth=size;c.beginPath();c.moveTo(...points[0]);for(let i=1;i<points.length;i++)c.lineTo(...points[i])
    c.stroke();c.setLineDash([])
  }
  text(text,x,y,color,size=13,align='left',bold=500,width=200){
    const c=this.c
    c.textAlign=align;c.textBaseline='middle';c.font=bold+' '+size+'px '+textStyle;c.fillStyle=color
    c.fillText(text,x,y,width)
  }
  paint(){
    const c=this.c,s=this.s
    c.setTransform(this.ratio,0,0,this.ratio,0,0)
    c.clearRect(0,0,this.w,this.h)
    if(!this.scene)return
    const graph=this.mode==='graph'
    let step=graph?24*s:s
    while(step<10)step*=2
    if(graph){
      c.fillStyle='#28404d'
      for(let x=this.x%step;x<this.w;x+=step)for(let y=this.y%step;y<this.h;y+=step)c.fillRect(x,y,1.4,1.4)
    }else{
      for(let x=this.x%step;x<this.w;x+=step)this.line([[x,0],[x,this.h]],'#1a3341')
      for(let y=this.y%step;y<this.h;y+=step)this.line([[0,y],[this.w,y]],'#1a3341')
    }
    this.fitLabel.textContent=this.toFit?tr('适应画布','Fit'):Math.round(s/this.scale*100)+'%'
    c.save();c.translate(this.x,this.y);c.scale(s,s)
    if(graph)this.drawGraph()
    else this.drawLayout()
    c.restore()
  }
  circle(x,y,r,fill,edge=null,width=1){
    const c=this.c
    c.beginPath();c.arc(x,y,r,0,Math.PI*2)
    if(fill){c.fillStyle=fill;c.fill()}
    if(edge){c.strokeStyle=edge;c.lineWidth=width;c.stroke()}
  }
  gear(x,y,r,color,bg){
    const c=this.c
    c.save();c.translate(x,y);c.scale(r,r)
    this.circle(0,0,.76,color)
    c.fillStyle=color
    for(let i=0;i<8;i++){c.rotate(Math.PI/4);c.fillRect(-.17,-.97,.34,.3)}
    this.circle(0,0,.34,bg)
    c.restore()
  }
  drawGraph(){
    const c=this.c,{nodes,links}=this.scene
    const colors={input:'#83c8f8',output:'#ffcf7b',step:'#6ee1c1'}
    const sockets=[],near=new Set()
    for(const {a,b,items} of links){
      const active=this.focus===a||this.focus===b
      if(active){near.add(a);near.add(b)}
      const color=active?'#83e5d1':this.focus?'#395161':'#6e92a6'
      const mid=n=>n.y+n.h/2,center=n=>n.x+n.w/2
      const points=[]
      let x,y
      if(a.x===b.x&&Math.abs(a.y-b.y)<=205){
        const down=a.y<b.y
        x=center(a);y=(mid(a)+mid(b))/2
        points.push([x,a.y+(down?a.h:0)],[x,b.y+(down?0:b.h)])
      }else{
        const sign=a.x<=b.x?1:-1,ax=a.x+(sign>0?a.w:0),bx=b.x+(sign>0?0:b.w)
        const ay=mid(a),by=mid(b)
        x=(ax+bx)/2;y=(ay+by)/2
        if(Math.abs(a.x-b.x)<=322&&a.x!==b.x){
          points.push([ax,ay],[x,ay],[x,by],[bx,by])
        }else{
          const x1=ax+sign*25,x2=bx-sign*25
          // The step grid has a free horizontal channel between its rows.
          // Input cards may have a different pitch, so use the receiving row.
          y=a.kind==='input'?b.y+(ay<by?-36:b.h+36):a.y+(by<ay?-36:a.h+36)
          points.push([ax,ay],[x1,ay],[x1,y],[x2,y],[x2,by],[bx,by])
        }
      }
      this.line(points,color,active?3:2)
      const [u,v]=points.at(-1),[pu,pv]=points.at(-2)
      c.save();c.translate(u,v);c.rotate(Math.atan2(v-pv,u-pu))
      this.line([[-13,-5],[-6,0],[-13,5]],color,2.5)
      c.restore()
      sockets.push([...points[0],colors[a.kind]],[u,v,colors[b.kind]])
      if(nodes.length<=6||active){
        const txt=label(items[0])+(items.length>1?' +'+(items.length-1):'')
        c.font='12px '+textStyle
        const w=Math.min(86,Math.max(36,c.measureText(txt).width+14))
        this.rect(x-w/2,y-12,w,24,'#142c3a',6,color,1)
        this.text(txt,x,y,'#d2e4ec',12,'center',500,w-8)
      }
    }
    for(const n of nodes){
      const {x,y,w,h,kind}=n,col=colors[kind],active=this.focus===n
      c.globalAlpha=!this.focus||near.has(n)||active?1:.5
      this.rect(x,y+5,w,h,'#081922',12)
      this.rect(x,y,w,h,active?'#203f4f':'#183544',12,active?col:'#365563',active?2:1)
      this.rect(x+17,y+18,34,34,col+'22',8)
      if(kind==='step')this.gear(x+34,y+35,11,col,'#183544')
      else{
        const d=1
        this.line([[x+24,y+35],[x+44,y+35]],col,2)
        this.line([[x+34+2*d,y+29],[x+34+10*d,y+35],[x+34+2*d,y+41]],col,2)
      }
      this.text(n.name,x+62,y+35,col,13,'left',600,143)
      this.text(n.title,x+18,y+71,'#eff9fb',19,'left',650,w-36)
      this.text(n.info,x+18,y+95,'#bdd1dc',13,'left',500,w-36)
    }
    c.globalAlpha=1
    for(const [x,y,color] of sockets)this.circle(x,y,4.5,'#102530',color,2)
  }
  drawEntity(v){
    const {x,y,w,h,e,m,kind}=v,c=this.c,col=palette[kind]||palette.signal
    const dark='#142c38',r=Math.min(w,h)/2
    c.save();c.translate(x,y)
    if(m){
      const b='#1f5755',size=Math.min(.64,r*.54)
      this.rect(.06-w/2,.06-h/2,w-.12,h-.12,b,.16,col,.055)
      for(const i of [-1,1])for(const j of [-1,1])this.circle((w/2-.25)*i,(h/2-.25)*j,.055,col)
      const titled=this.s*r>30&&w>1
      const offset=titled?-.18:0
      this.gear(0,offset,size,col,b)
      if(titled)this.text(label(m.recipe),0,size+.12,'#dcfff5',Math.min(.42,Math.max(.28,12/this.s)),'center',600,w-.4)
      else if(this.s>5)this.text(v.id,0,0,'white',size*.57,'center',700,size*.65)
      const slots=m.upgrades.reduce((n,v)=>n+v.count,0)
      if(slots)for(let i=0;i<slots;i++)this.rect(-w/2+.39+(w-.8)*i/slots,-h/2+.18,(w-.8)/slots*.78,.13,'#dcacf7',.025)
    }else{
      c.rotate(angle(e.direction||0))
      const arrow=(x,y,color=dark)=>{
        this.line([[x-.19,y+.11],[x,y-.11],[x+.19,y+.11]],color,.09)
      }
      if(kind==='belt'||kind==='tunnel'){
        this.rect(-.465,-.49,.93,.98,col,.07)
        arrow(0,0)
        if(kind==='tunnel'){
          const end=e.type==='input'?-.35:.35
          this.line([[-.33,end],[.33,end]],dark,.11)
        }
      }else if(kind==='splitter'){
        this.rect(-.97,-.475,1.94,.95,col,.14)
        for(const side of [-1,1]){
          if(e.output_priority===(side<0?'left':'right'))this.rect(side*.5-.37,-.36,.74,.72,'#ffe8ef',.12)
          arrow(side*.5,0)
        }
        this.line([[0,-.3],[0,.3]],dark,.05)
      }else if(kind==='arm'){
        this.rect(-.335,-.35,.67,.70,'#5d4231',.12,col,.052)
        if(e.pickup_position){
          c.rotate(-angle(e.direction||0))
          const [px,py]=e.pickup_position,[dx,dy]=e.drop_position
          const scale=.33/Math.hypot(px,py)
          this.line([[px*scale,py*scale],[0,0]],'#fff1ce',.095)
          this.circle(px*scale,py*scale,.095,'#fff1ce')
          c.rotate(Math.atan2(dx,-dy))
          this.line([[0,0],[0,-.40]],col,.092);arrow(0,-.33,col)
        }else{
          this.circle(0,-.11,.147,col)
          this.line([[0,0],[0,.43]],col,.092)
          c.rotate(Math.PI);arrow(0,-.35,col)
        }
      }else if(kind==='pump'){
        this.rect(-.43,-.94,.86,1.88,'#244e68',.16,col,.09)
        arrow(0,0,col)
      }else if(kind==='beacon'){
        this.rect(.06-w/2,.06-h/2,w-.12,h-.12,'#493764',.22,col,.09)
        for(const ring of [.45,.76])this.circle(0,0,r*ring,null,col,.055)
        this.circle(0,0,r*.2,col)
        for(const i of [-1,1])this.circle(i*r*.76,0,r*.12,'#fff0ff')
      }else if(kind==='roboport'){
        this.rect(.08-w/2,.08-h/2,w-.16,h-.16,'#4c4034',.26,col,.11)
        this.circle(0,0,r*.55,'#7a6741',col,.14)
        for(const a of [-1,1])for(const b of [-1,1])this.circle(a*r*.70,b*r*.70,r*.12,col)
      }else if(kind==='pole'){
        this.rect(.115-w/2,.115-h/2,w-.23,h-.23,'#304d63',.1,col,.055)
        this.line([[-.19,-.19],[.19,.19]],col,.065)
        this.line([[.19,-.19],[-.19,.19]],col,.065)
      }else if(kind==='pipe'||kind==='pipe-to-ground'){
        this.rect(-.36,-.36,.72,.72,'#1e5376',.17,col,.1)
        if(kind==='pipe-to-ground')this.line([[-.29,.2],[.29,.2]],col,.08)
        else this.circle(0,0,.11,col)
      }else if(kind==='tank'){
        this.circle(0,0,r-.08,'#224c63',col,.09)
        this.circle(0,0,r*.74,null,col,.05)
        this.line([[-r*.55,0],[r*.55,0]],col,.08)
      }else{
        c.rotate(-angle(e.direction||0))
        this.rect(.08-w/2,.08-h/2,w-.16,h-.16,col,.1)
        this.text(kind==='chest'?'▣':e.name==='arithmetic-combinator'?'×':e.name==='decider-combinator'?'?':'K',0,0,dark,.52,'center',700,.7)
      }
    }
    c.restore()
    if(this.focus===v)this.rect(x-w/2-.04,y-h/2-.04,w+.08,h+.08,null,.13,'#fff',2/this.s)
  }
  drawLayout(){
    const {summary,layout,entities,w,h}=this.scene,c=this.c
    this.rect(0,0,w,h,'#20384755',0,'#436272',1/this.s)
    if(this.power){
      c.save();c.beginPath();c.rect(0,0,w,h);c.clip()
      c.beginPath()
      for(const {x,y,spec,kind} of entities)if(kind==='pole'){
        const r=spec.radius
        c.rect(x-r,y-r,2*r,2*r)
      }
      c.fillStyle='#76cbf523';c.fill()
      c.strokeStyle='#71cef677';c.lineWidth=.8/this.s;c.stroke();c.restore()
    }
    const net=this.item==='@startup'&&summary.startup_network
    if(net)for(const id of net.roboports){
      const {x,y}=entities[id-1],r=net.radius
      this.rect(x-r,y-r,2*r,2*r,'#ffce671e',0,'#ffd575aa',1/this.s)
    }
    for(const v of entities){
      if(this.item&&!v.keys.has(this.item)&&!(v.kind==='pole'&&this.power))c.globalAlpha=.22
      if(this.item&&v.keys.has(this.item))this.rect(v.x-v.w/2,v.y-v.h/2,v.w,v.h,'#61f7e655')
      this.drawEntity(v)
      c.globalAlpha=1
    }
    const wire=(items,col)=>{
      for(const [a,conn,b] of items){
        const p=entities[a-1],q=entities[b-1]
        const points=[[p.x,p.y],[q.x,q.y]],color=col||(conn===1||conn===3?'#ff8b84':'#87ff7a')
        this.line(points,'#0c2533bd',Math.max(.1,3/this.s))
        this.line(points,color,Math.max(.04,1.5/this.s))
        for(const [x,y] of points)this.circle(x,y,.09,color)
      }
    }
    if(this.power)wire(layout.copper,'#fdce80')
    wire(layout.reserve_wires)
    wire(layout.quota_wires)
    wire(layout.startup_wires)
    if(layout.feed_wires)wire(layout.feed_wires)
    if(net){
      const {x,y}=entities[net.provider-1]
      this.circle(x,y,Math.max(.67,4/this.s),null,'#ffdf73',1.8/this.s)
    }
    if(this.item)for(const v of summary.startup){
      if(this.item!=='@startup'&&this.item!==v.material)continue
      const {x,y}=entities[(v.box||v.port)-1]
      const r=Math.max(.67,4/this.s)
      this.circle(x,y,r,null,'#071e2d',3.6/this.s)
      this.circle(x,y,r,null,'#ffdf73',1.8/this.s)
    }
    if(this.focus?.links){
      const active=this.focus
      if(active.kind==='beacon'){
        const d=active.w/2+active.spec.radius
        this.rect(active.x-d,active.y-d,2*d,2*d,'#d9a2ff17',.1,'#d9a2ffb0',1.4/this.s)
      }
      for(const v of active.links)this.rect(v.x-v.w/2,v.y-v.h/2,v.w,v.h,'#d9a2ff25',.15,'#f6d5ff',2/this.s)
    }
    if(this.focus?.e.pickup_position){
      const {x,y,e}=this.focus,[a,b]=e.pickup_position,[d,f]=e.drop_position
      this.line([[x+a,y+b],[x,y],[x+d,y+f]],'#071e2d',.21)
      this.line([[x+a,y+b],[x,y]],'#fff1ce',.11)
      this.line([[x,y],[x+d,y+f]],'#ffb054',.11)
      this.circle(x+a,y+b,.15,'#fff1ce','#071e2d',.04)
      this.rect(x+d-.15,y+f-.15,.30,.30,'#ffb054',.025,'#071e2d',.04)
    }
    if(summary.body_area<summary.area){
      c.save();c.setLineDash([5/this.s,4/this.s]);c.lineWidth=1.5/this.s
      c.strokeStyle='#70ead0';c.strokeRect(...summary.body_origin,...summary.body_span);c.restore()
    }
    const bySide={left:[],right:[],top:[],bottom:[]}
    for(const v of summary.startup||[])if(v.port)bySide.top.push({role:'start',item:v.material,position:layout.entities[v.port-1].position})
    if(this.item!=='@startup')for(const p of summary.ports){
      bySide[p.edge].push(p.net?{...p,item:p.net}:p)
      if(p.continuation)bySide[p.continuation.edge].push({...p.continuation,role:'next',item:p.item})
    }
    c.setTransform(this.ratio,0,0,this.ratio,0,0)
    for(const [edge,list] of Object.entries(bySide))if(list.length)this.ports(edge,list)
    if(this.item==='@startup'){
      const notes=[]
      const note=(id,txt)=>{
        const v=entities[id-1],x=this.x+v.x*this.s,y=this.y+v.y*this.s
        if(x>=0&&x<=this.w&&y>=0&&y<=this.h)notes.push({x,y,txt})
      }
      if(net){
        note(net.provider,tr('集中供货箱','Provider chest'))
        note(net.roboports[0],tr('物流机器人 × ','Logistic robots × ')+net.robots)
      }
      for(const v of summary.startup)if(v.box)note(v.box,v.mode==='request'?tr('申请箱','Requester chest'):label(v.material)+' × '+v.count+tr(' · 木箱',' · Wooden chest'))
      const top=this.w<640?114:82
      if(notes.length*30>this.h-top-60)return
      notes.sort((a,b)=>a.y-b.y)
      let last=top-32
      for(const [i,v] of notes.entries()){
        const y=cap(v.y,last+30,this.h-48-30*(notes.length-1-i)),x=v.x+184<this.w?v.x+111:v.x-111
        last=y
        this.line([[v.x,v.y],[x,y]],'#f9cc80',1.3)
        this.rect(x-69,y-12,138,24,'#152b37',5,'#c6a665')
        this.text(v.txt,x,y,'#ffe6a6',12,'center',600,130)
      }
    }
  }
  ports(edge,list){
    const {w,h,l,t}=this.scene,s=this.s
    const side=edge==='left'||edge==='right',sign=edge==='left'||edge==='top'?-1:1
    const axis=side?'y':'x',max=side?this.h-42:this.w-8,min=side?(this.w<640?100:64):8
    const origin=(side?this.x:this.y)+(sign===1?(side?w:h)*s:0)
    const span=side?Math.min(108,(this.w-w*this.scale)/2-16):102
    const pos=e=>side?this.y+(e.position.y-t)*s:this.x+(e.position.x-l)*s
    const xy=(a,b)=>side?[a,b]:[b,a]
    const space=Math.min(side?34:span+5,(max-min)/list.length)
    const width=Math.max(32,side?span:space-4)
    list.sort((a,b)=>a.position[axis]-b.position[axis])
    let last=min-space*.5
    for(const [i,p] of list.entries()){
      const source=pos(p)
      const target=cap(source,last+space,max-(list.length-i-.5)*space)
      last=target
      const col=p.role==='input'?'#9cddff':p.role==='next'?'#81edd1':'#f9cc80'
      const [x,y]=xy(origin+sign*(side?width/2+12:24),target)
      const txt=(p.role==='next'?tr('续接 ','Continue '):p.role==='start'?tr('启动 ','Start '):p.role==='input'?tr('进 ','In · '):p.combined?tr('合出 ','Combined '):p.surplus?tr('副产 ','Byproduct '):tr('出 ','Out · '))+label(p.item)+(p.quality?' · '+label(p.quality):'')
      if(this.item&&this.item!==p.item&&!(this.item==='@startup'&&p.role==='start'))this.c.globalAlpha=.35
      this.line([xy(origin,source),xy(origin+sign*5,source),xy(origin+sign*10,target)],col,1.3)
      const height=side?cap(space-1,11,24):24
      this.rect(x-width/2,y-height/2,width,height,'#142e3d',5,'#385563')
      this.text(txt,x,y,col,Math.min(12,height-1),'center',550,width-7)
      this.c.globalAlpha=1
    }
  }
}
