import {Board,label,fmt,sides,rate} from './drawing.js'

const client={version:'@display@',release:'@RELEASE@',build:'@build@',commit:'@commit@'}
const $=id=>document.getElementById(id)
const state={session:'',plan:null,source:null,job:null,result:null,view:null,edited:false,busy:false}
const board=new Board($('canvas'),$('hover'),$('legend'),$('fit'))
const categories={belts:'传送带与地下带',arms:'机械臂',poles:'供电设施',pipes:'地上管道',buried_pipes:'地下管道',tanks:'可读储罐',chests:'成品箱'}
const multiple=new Set(['belts','arms','poles'])
const shapeList=[['tall','瘦高',1,2],['portrait','偏高',2,3],['square','正方',1,1],['landscape','偏宽',3,2],['wide','矮胖',2,1]]
const bounds={seed:['随机种子',0,2147483647],workers:['线程数',1,16],islands:['独立起点',1,64],rounds:['迭代轮次',0,32],samples:['每轮样本',2,32],passes:['内循环上限',1,512]}
const opposite={left:'right',right:'left',top:'bottom',bottom:'top'}
const edgeMode={left:'从左侧进料',top:'从上侧进料',right:'从右侧进料',bottom:'从下侧进料'}
const modeName={static:'静态复核',warm:'静态 + FB 热启动',cold:'静态 + FB 冷启动'}
const guideName={off:'关闭',cpu:'CPU 反向距离',cuda:'CUDA 反向距离'}
const keys=o=>Object.keys(o||{})
function startupReason(v){
  const blocked=new Map((v.blocked_sources||[]).map(b=>[b.stock,b.stop_at]))
  if(!blocked.size)return ''
  const stocks=[...blocked].map(([stock,level])=>label(stock)+' 库存达到'+(level?' '+level:'上限')).join('或')
  return ' '+stocks+' 时会暂停联产，首批原料可能攒不齐。请按标记投料一次。'
}

function node(tag,text='',cls=''){
  const el=document.createElement(tag)
  if(text!=='')el.textContent=text
  if(cls)el.className=cls
  return el
}
function action(text,fn){
  const b=node('button',text)
  b.type='button';b.onclick=fn
  return b
}
function numeric(title,lo,hi,id){
  const row=node('label',title),el=node('input')
  Object.assign(el,{type:'number',required:true,min:lo,max:hi,id})
  row.append(el);return row
}
function checked(title,value,group,active,type='checkbox'){
  const row=node('label','','check'),box=node('input')
  Object.assign(box,{type,value,name:group,checked:active})
  row.append(box,node('span',title));return row
}
function options(el,entries,value){
  el.replaceChildren(...entries.map(([k,name])=>new Option(name,k)))
  if(value!==undefined)el.value=value
}
const notify=message=>{
  const toast=$('toast');clearTimeout(toast.timer)
  toast.textContent=message;toast.hidden=false
  toast.timer=setTimeout(()=>toast.hidden=true,3600)
}
function message(text=''){$('message').hidden=!text;$('message').textContent=text}
function showError(error,assessment){
  const ctx=state.attempt||{}
  const d=error.diagnostic||{id:'FCC-W-'+crypto.randomUUID().slice(0,12),operation:ctx.op||'web',
    stage:ctx.op==='prepare'?'读取计划文件':'网页操作',code:'web.failed',error:error.message,source:'web',utc:new Date().toISOString()}
  message(d.stage+' · '+d.error)
  const save=action('导出错误报告',()=>{
    const record={schema:'factorycc.diagnostic.v1',diagnostic:d,client,settings:ctx.settings,accept:ctx.accept,assessment}
    const doc=ctx.source
    const data=doc?.schema==='factorycc.diagnostic.v1'?doc.snapshot:doc?.schema==='factorycc.synthesis.v1'?doc.production:doc
    if(data?.planner||data?.schema==='factorycc.production.v1'){
      const snap=record.snapshot=structuredClone(data)
      delete snap.signature;delete snap.token
      const factory=snap.planner||snap
      factory.name='FactoryCC'
      delete factory.notes;delete factory.blueprint_strings
      const clean=floor=>{
        if(!Array.isArray(floor?.lines))return
        for(const row of floor.lines)if(row&&typeof row==='object'){delete row.comment;clean(row)}
      }
      clean(factory.top_floor)
    }
    download(JSON.stringify(record,null,2),'.json',d.id)
  })
  save.title='包含可用的生产快照、Mod 清单与编译设置。去除工厂名、备注和附带蓝图。只下载到本机。'
  $('message').append(node('small',d.id),save)
}
function deliverable(){
  return state.result?.assessment.passed&&!state.result.rechecking
}
function lock(busy){
  state.busy=busy
  $('fields').disabled=busy||!state.plan||!state.session
  $('compile').disabled=busy||!state.plan||!state.session
  $('reset').disabled=busy||!state.plan
  $('open').disabled=$('sample').disabled=busy||!state.session
  $('accept').disabled=busy||!state.plan||$('delivery').value==='chest'||state.cap?.accepts.length===1
  $('save').disabled=!state.plan||busy
  $('copy').disabled=busy||!state.session||!deliverable()
  $('verify').disabled=busy||!state.session||!state.result||($('accept').value!=='static'&&state.view?.layout.ir.delivery==='chest')
  $('report').disabled=busy||!state.result
  $('physical').disabled=!state.view
}
async function api(op,payload={},id=crypto.randomUUID()){
  const reply=await fetch('/api',{method:'POST',headers:{'Content-Type':'application/json'},
    body:JSON.stringify({v:1,player:1,session:state.session,request:id,body:{op,...payload}})})
  const response=await reply.json()
  if(op==='hello'&&response.build!==client.build){
    const backend=response.build||response.version||response.diagnostic?.backend||'未知'
    const reason='构建不匹配。后端 '+backend+'，网页 '+client.build+'。请刷新网页并检查正在运行的后端。'
    $('backend').textContent='后端构建不匹配'
    throw Object.assign(Error(reason),{diagnostic:response.diagnostic&&{...response.diagnostic,error:reason}})
  }
  if(!response.ok){
    if(response.kind==='session'){
      state.session='';$('backend').textContent='连接已过期 · 刷新后重新导入';$('backend').classList.remove('live')
    }
    throw Object.assign(Error(response.error||'请求失败'),{diagnostic:response.diagnostic})
  }
  return response
}
async function guard(fn){
  if(state.busy)return
  lock(true);message();state.attempt={}
  try{await fn()}catch(e){showError(e);showSummary()}
  finally{lock(false)}
}
function openTab(name){
  for(const btn of $('tabs').children){
    btn.setAttribute('aria-pressed',String(btn.dataset.tab===name))
    $(btn.dataset.tab).hidden=btn.dataset.tab!==name
  }
  $('settings').scrollTop=0
}
function setShape(shape){
  const index=shapeList.findIndex(v=>v[0]===shape),slider=$('ratio')
  slider.dataset.shape=shape;slider.value=index<0?2:index
  slider.classList.toggle('automatic',index<0)
  $('auto').setAttribute('aria-pressed',String(index<0))
  for(const [i,b] of [...$('shapes').children].entries())b.setAttribute('aria-pressed',String(index===i))
  const text=index<0?'自动选择紧凑外形，保留进料方向。':
    shapeList[index][1]+' · 目标宽高比 '+shapeList[index].slice(2).join(' ∶ ')
  $('ratioHint').textContent=text;slider.setAttribute('aria-valuetext',text)
}
function showInputs(plan,s){
  const risk=$('accumulation')
  risk.replaceChildren()
  if(s.reliability!==undefined){
    const row=numeric('冷启动成功概率（%）',0,100,'reliability')
    row.lastChild.step='any'
    row.lastChild.value=+(s.reliability*100).toPrecision(14)
    risk.append(row)
    for(const [stock,v] of Object.entries(plan.accumulation))risk.append(node('p',
      '自动积累 '+label(v.material)+' × '+v.batch+'。初始设置 '+Number((100*v.target).toPrecision(12))+
      '% 时为 '+label(stock)+' 预留至少 '+v.required+' 件空间。更改概率后按新值编译。','note'))
  }
  if(s.risk_horizon!==undefined){
    const row=numeric('持续生产库存评估时长（秒）',1,86400,'risk_horizon')
    row.lastChild.value=s.risk_horizon
    risk.append(row)
  }
  const charges=plan.startup||[]
  $('startup').hidden=!charges.length
  $('charges').replaceChildren(...charges.map(v=>node('p',label(v.material)+(v.kind==='item'?
    (v.shared?' · '+v.machines+' 台机器共用回收带，每段带头放 '+v.count+' 件。箱数和位置见编译报告。':
    ' · '+v.machines+' 个箱，每箱 '+v.count+' 件，共 '+(v.machines*v.count)+' 件。'):
    ' · '+fmt(v.temperature)+' °C，回路在制量 '+fmt(v.working)+'，另留 '+fmt(v.margin)+'。请持续供液到自动停泵。标记是罐内读数，实际投料还包括管网与机器存量。')+startupReason(v),'note')))
  for(const g of plan.liquid_guards||[])$('charges').append(node('p',label(g.fluid)+' 回流优先，罐存高于 '+fmt(g.minimum)+' 后才开启回路外的 '+g.consumers.length+' 道工序。','note'))
  $('boxChoice').hidden=!charges.some(v=>v.kind==='item')
  $('startup_mode').value=s.startup_mode||'manual'
  $('edges').replaceChildren()
  for(const [item,n] of Object.entries(plan.supplies)){
    const row=node('div','','inlet')
    const direction=node('label',label(item)+' · 计划 '+fmt(n.supply)+'/s')
    row.title=item
    const select=node('select');select.dataset.item=item
    select.add(new Option('自动安排',''))
    for(const [side,name] of Object.entries(edgeMode))select.add(new Option(name,side))
    if(n.kind==='item'){
      const g=node('optgroup');g.label='贯通带 · 可重复拼接'
      for(const k of keys(edgeMode))g.append(new Option(sides[k]+'进'+sides[opposite[k]]+'出 · 贯通',k+'+'))
      select.append(g)
    }
    const r=s.input_rules?.[item]
    if(r)select.value=r.edge+(r.through?'+':'')
    direction.append(select)
    const caption=node('label','上限 / 秒'),limit=node('input')
    limit.type='number';limit.min='0';limit.step='any';limit.placeholder='不限'
    limit.dataset.item=item;limit.value=s.input_limits?.[item]??''
    limit.setAttribute('aria-label',label(item)+'每秒进料上限')
    caption.append(limit);row.append(direction,caption);$('edges').append(row)
    if(plan.perishable?.[item]){
      const field=numeric(label(item)+' · 入口新鲜度（%）',0,100,'fresh-'+item)
      const el=field.lastChild
      el.required=false;el.step='any';el.dataset.fresh=item;el.placeholder='留空比较不同新鲜度'
      if(s.freshness?.[item])el.value=100*s.freshness[item]
      $('edges').append(field)
    }
  }
  $('reserve').checked=!!s.reserves?.length
  $('reservePanel').hidden=!keys(plan.consumers).length
  $('reserveRows').replaceChildren()
  for(const [item,steps] of Object.entries(plan.consumers)){
    const group=node('section');group.dataset.item=item
    const rule=s.reserves?.find(r=>r.fluid===item)
    const min=numeric(label(item)+' · 保留量',1,2147483647,'minimum-'+item)
    min.lastChild.value=rule?.minimum??''
    group.append(min)
    for(const step of steps)group.append(checked(step.ordinal+' · '+label(step.recipe)+' × '+step.count,step.id,'consumer',!!rule?.consumers.includes(step.id)))
    $('reserveRows').append(group)
  }
}
function describe(v){
  if(v.kind==='belt')return fmt(v.speed)+'/s · 地下跨度 '+v.span+(v.splitter?' · 可分流':'')
  if(v.kind==='arm'){
    const reach=$('adjustable').checked&&v.adjustment?'可达 '+v.adjustment:'固定 '+v.reach+' 格'
    return reach+' · 抓取 '+v.hand+' · '+fmt(v.rotation*21600)+'°/秒 · '+fmt(v.watts/1000)+' kW'+(v.full?' · 满手再转运':'')
  }
  if(v.kind==='pole')return '覆盖半径 '+v.radius+' · 线长 '+v.wire+' · '+v.connections+' 个接头'
  if(v.kind==='tank')return '容量 '+v.volume+' · '+v.ports.length+' 个管口'
  return v.span?'地下跨度 '+v.span:v.slots?v.size.join(' × ')+' · '+v.slots+' 个槽位':v.size.join(' × ')+' 格'
}
function showDevices(plan,s){
  $('armOption').hidden=s.adjustable===undefined
  $('adjustable').checked=!!s.adjustable
  const arms=[]
  $('adjustable').onchange=()=>arms.forEach(update=>update())
  $('deviceRows').replaceChildren()
  $('catalog').textContent=(state.source.hardware?'游戏实测目录':'内置原型目录')+' · '+plan.base+' · '+label(plan.planet)
  for(const [key,title] of Object.entries(categories)){
    const section=node('section');section.dataset.group=key
    section.append(node('h3',title))
    const choices=plan.options[key],selected=s.allowed_devices[key]||plan.defaults[key]
    if(!choices.length)section.append(node('p','本次采集未找到可用原型。','note'))
    for(const device of choices){
      const row=checked(label(device.name),device.name,key,selected.includes(device.name),multiple.has(key)?'checkbox':'radio')
      row.title=[device.name,device.tunnel,device.splitter].filter(Boolean).join(' / ')
      const detail=node('small',describe(device))
      if(device.kind==='arm'){
        const update=()=>{
          detail.textContent=describe(device)
          const offset=$('adjustable').checked&&device.adjustment?(device.vectors.offset?' · 可调落点':' · 默认落点'):''
          row.title=device.name+'\n默认臂长 '+device.reach+' 格 · 伸缩 '+fmt(device.extension*60)+' 格/秒'+offset+'\n旋转和伸缩同时进行，实际搬运量还取决于供料、带速和抓取量。'
        }
        arms.push(update);update()
      }
      row.lastChild.append(detail);section.append(row)
    }
    $('deviceRows').append(section)
  }
  $('rejected').hidden=!keys(plan.rejected).length
  $('rejected').lastElementChild.replaceChildren(...Object.entries(plan.rejected).map(([k,v])=>node('p',label(k)+' · '+v)))
}
function fill(){
  const p=state.plan,s=p.settings
  $('fixed').value=s.fixed_machines?'fixed':'resize'
  $('beaconOption').hidden=s.optimize_beacons===undefined
  $('optimizeBeacons').checked=!!s.optimize_beacons
  $('surplusBlock').hidden=!Object.keys(p.surplus||{}).length
  $('retentionBlock').hidden=!keys(p.outlet_rules).length
  $('retentionRows').replaceChildren()
  for(const k of keys(p.outlet_rules)){
    const row=numeric(label(k),1,1000000000,'reserve-out-'+k),input=row.lastChild
    input.dataset.material=k
    input.value=s.outlet_reserves?.[k]??''
    input.placeholder='自动 '+fmt(p.outlet_rules[k].automatic)
    input.required=false
    $('retentionRows').append(row)
  }
  for(const k of ['limit','delivery','surplus_output','regulation','signals','input_tier','input_layout'])$(k).value=s[k]??''
  for(const k of keys(bounds))$(k).value=s.optimization[k]
  $('searchMode').value=s.optimization.mode
  $('intensity').value=s.optimization.intensity
  for(const k of ['auto_workers','auto_limit'])$(k).checked=s.optimization[k]
  $('max_area').value=s.optimization.max_area??''
  $('feedback').checked=s.optimization.feedback
  setShape(s.optimization.shape)
  const choices=state.cap.guides.map(k=>[k,guideName[k]])
  if(!state.cap.guides.includes(s.optimization.guide))choices.push([s.optimization.guide,guideName[s.optimization.guide]+'（本机不可用）'])
  options($('guide'),choices,s.optimization.guide)
  options($('accept'),state.cap.accepts.filter(k=>k==='static'||!p.objectives&&k===(p.startup?'cold':'warm')).map(k=>[k,modeName[k]]),'static')
  $('runtime').textContent='C++ '+state.cap.version+' · '+state.cap.guides.map(k=>guideName[k]).slice(1).join('、')+
    (state.cap.accepts.includes('warm')?'。已连接独立 FactoryBench 环境。':'。本机已启用原生静态复核。')
  showInputs(p,s);showDevices(p,s);refresh()
}
function refresh(){
  const automatic=$('searchMode').value==='auto'
  $('intensity').disabled=!automatic
  for(const k of ['workers','limit','rounds','islands','samples','passes']){
    const hidden=k==='workers'?$('auto_workers').checked:k==='limit'?$('auto_limit').checked:automatic
    $(k).disabled=hidden
    $(k).parentElement.hidden=hidden
  }
  const g=state.plan.graph
  $('autoHint').textContent=automatic?'首轮直接参与评选。规划含 '+g.freedom.groupable_rows+' 道可分组工序、'+g.constraints.return_materials+' 种回流物料，每道工序最多 '+g.constraints.max_inputs+' 种输入。实际分配见验收报告。':'按指定的起点数、轮次和内循环上限试排。'
  const chest=$('delivery').value==='chest'
  if(chest){$('accept').value='static';$('regulation').value='off'}
  const direct=!!state.plan.objectives&&!keys(state.plan.targets).length
  $('delivery').closest('label').hidden=direct
  $('regulation').disabled=chest||direct
  const guard=$('reserve').checked
  const locked=guard||!!state.plan.startup
  if(locked)$('fixed').value='fixed'
  $('fixed').disabled=locked;$('reserveRows').hidden=!guard
  const owners=new Set(Array.from($('reserveRows').querySelectorAll('input[type=checkbox]:checked'),c=>c.value))
  for(const row of $('reserveRows').children){
    row.querySelector('input[type=number]').disabled=!guard||!row.querySelector('input[type=checkbox]:checked')
    for(const box of row.querySelectorAll('input[type=checkbox]'))box.disabled=guard&&!box.checked&&owners.has(box.value)
  }
  for(const el of $('deviceRows').children){
    const k=el.dataset.group
    el.hidden=k==='chests'?!chest:k==='tanks'?!guard&&!state.plan.liquid_guards&&!state.plan.startup?.some(v=>v.kind==='fluid')&&
      !Object.values(state.plan.outlet_rules||{}).some(v=>v.kind==='fluid'):['pipes','buried_pipes'].includes(k)?!state.plan.fluids:false
  }
  $('gap').textContent=$('input_layout').value==='centralized'?'同料入口并排，同种物品按入口均分需求。同侧不同原料组之间至少留两格。':'同种原料可分散到多个入口，靠近各自机列。'
  const rules=[...$('edges').querySelectorAll('select')].filter(c=>c.value)
  const axis=c=>['top','bottom'].includes(c.value.replace('+',''))
  const pass=rules.filter(c=>c.value.endsWith('+'))
  $('edgeHint').textContent=pass.length===0?'可以单独选边。贯通带在对侧接续下一座工厂。':
    pass.some(c=>axis(c)!==axis(pass[0]))?'贯通带需要沿同一方向拼接。':
    rules.some(c=>!pass.includes(c)&&axis(c)===axis(pass[0]))?'其他原料不能占用接缝，请选自动或另外两侧。':
    (axis(pass[0])?'上下拼接，其他原料默认从左侧进。':'左右拼接，其他原料默认从上侧进。')+'成图后显示理论座数。'
}
function settings(){
  const f={optimization:{guide:$('guide').value,shape:$('ratio').dataset.shape,feedback:$('feedback').checked},
    limit:+$('limit').value,fixed_machines:$('fixed').value==='fixed',allowed_devices:{},
    delivery:$('delivery').value,regulation:$('regulation').value,signals:$('signals').value,input_layout:$('input_layout').value,input_tier:+$('input_tier').value}
  if(!$('startup').hidden)f.startup_mode=$('startup_mode').value
  if($('reliability')){
    const p=$('reliability').valueAsNumber
    if(!(p>0&&p<100)){openTab('inputs');throw Error('冷启动成功概率须大于 0 且小于 100%。')}
    f.reliability=p/100
  }
  if($('risk_horizon'))f.risk_horizon=$('risk_horizon').valueAsNumber
  if(!$('beaconOption').hidden)f.optimize_beacons=$('optimizeBeacons').checked
  if(!$('surplusBlock').hidden&&$('surplus_output').value)f.surplus_output=$('surplus_output').value
  for(const input of $('retentionRows').querySelectorAll('input'))if(input.value){
    f.outlet_reserves??=Object.create(null)
    f.outlet_reserves[input.dataset.material]=+input.value
  }
  if(!$('armOption').hidden)f.adjustable=$('adjustable').checked
  Object.assign(f.optimization,{mode:$('searchMode').value,intensity:$('intensity').value,
    auto_workers:$('auto_workers').checked,auto_limit:$('auto_limit').checked})
  if(f.optimization.auto_limit)f.limit=state.plan.settings.limit
  for(const key of keys(bounds))if(!$(key).disabled)f.optimization[key]=+$(key).value
  if($('max_area').value)f.optimization.max_area=+$('max_area').value
  for(const el of $('deviceRows').children)if(!el.hidden){
    const key=el.dataset.group
    const selected=new Set(Array.from(el.querySelectorAll('input:checked'),box=>box.value))
    f.allowed_devices[key]=state.plan.options[key].filter(v=>selected.has(v.name)).map(v=>v.name)
    if(!selected.size){openTab('hardware');throw Error('请至少选择一种'+categories[key])}
  }
  const rules=[]
  for(const el of $('edges').querySelectorAll('select'))if(el.value){
    const edge=el.value.replace('+','')
    rules.push([el.dataset.item,el.value.endsWith('+')?{edge,through:true}:{edge}])
  }
  if(rules.length)f.input_rules=Object.fromEntries(rules)
  const limits=[]
  for(const el of $('edges').querySelectorAll('input[data-item]'))if(el.value!==''){
    if(!(el.valueAsNumber>0)){openTab('inputs');el.focus();throw Error('供料上限需大于零，留空表示不限。')}
    limits.push([el.dataset.item,el.valueAsNumber])
  }
  if(limits.length||state.plan.settings.input_limits)f.input_limits=Object.fromEntries(limits)
  const fresh=[]
  for(const el of $('edges').querySelectorAll('input[data-fresh]'))if(el.value!==''){
    if(!(el.valueAsNumber>0&&el.valueAsNumber<=100)){openTab('inputs');el.focus();throw Error('入口新鲜度应大于 0 且不超过 100%。')}
    fresh.push([el.dataset.fresh,el.valueAsNumber/100])
  }
  if(fresh.length)f.freshness=Object.fromEntries(fresh)
  if($('reserve').checked){
    f.reserves=[]
    for(const row of $('reserveRows').children){
      const consumers=Array.from(row.querySelectorAll('input[type=checkbox]:checked'),box=>box.value)
      if(consumers.length)f.reserves.push({fluid:row.dataset.item,minimum:+row.querySelector('input[type=number]').value,consumers})
    }
    if(!f.reserves.length){openTab('inputs');throw Error('请至少选择一道可消耗余量的工序。')}
  }
  return f
}
function productName(p){
  const name=p.name.replace(/\[(?:img=|item=|fluid=|recipe=)[^\]]+\]/g,'').trim()
  if(name&&name!=='Planner snapshot')return name
  const names=keys(p.targets).filter(k=>p.targets[k]>(p.surplus?.[k]||0)).map(label)
  names.push(...keys(p.objectives||{}).map(label))
  if(!names.length)return "生产线"
  return names.slice(0,2).join('、')+(names.length>2?' 等':'')+'生产线'
}
function totals(items){
  return Object.entries(items).map(([name,v])=>label(name)+' '+rate(v,name)).join('、')
}
function figures(){
  const p=state.plan,r=state.result?.summary
  const g=p.graph
  const metrics=r?{'生产设备':r.machines+' 台','主体尺寸':r.body_span.join(' × '),'主体面积':fmt(r.body_area)+' 格',['完整蓝图 · '+fmt(r.area)+' 格']:r.width+' × '+r.height,["建造工时"+(r.construction.unpriced.length?" · 已估":"")]:labor(r.construction)}:
    {'计划设备':g.machines+' 台','生产工序':g.steps+' 组','外供原料':keys(p.supplies).length+' 种','对外输出':totals({...p.targets,...p.objectives})}
  $('figures').replaceChildren(...Object.entries(metrics).map(([name,value])=>{
    const el=node('div');el.append(node('small',name),node('strong',value));el.title=value;return el
  }))
  const badge=$('badge')
  badge.className=r?(state.edited||!deliverable()?'dirty':'ok'):''
  badge.textContent=r?(state.result.rechecking?'复核未完成':state.edited?'设置已更改':(modeName[state.result.assessment.mode])+(state.result.assessment.passed?'通过':'未通过')):
      state.example?'Planner 示例':'计划已导入'
}
function showSummary(){
  const result=state.result,p=state.plan
  const el=$('summary');el.replaceChildren()
  if(!p){el.textContent='支持 Factory Planner 快照和 FactoryCC 生产 IR。';return}
  if(!result){
    const g=p.graph
    const graph=node('b',g.nets+' 种物料 · '+g.edges+' 条工序依赖 · '+g.machine_ports+' 个机器端口')
    graph.title='每对有供需关系的工序按方向计一次。端口按计划台数展开，含燃料。'
    el.append(graph,'机器占地 '+g.machine_area+' 格，未计物流和供电。计划上限 '+g.machine_limit+' 台。')
    return
  }
  const r=result.summary,feeds=r.ports.filter(v=>v.continuation),profile=state.view.profile
  if(result.rechecking)el.append(node('b','上次报告为'+modeName[result.assessment.mode]+'，请重新复核通过后取图。'))
  if(state.edited)el.append(node('b','当前图仍对应上次编译'))
  if(!profile)el.append(node('b','已重放保存的设计 · 点击编译将从生产计划重新搜索'))
  if(r.startup?.length)el.append(node('b','可在物料菜单中定位启动投料'))
  if(feeds.length){
    const first=feeds[0],vertical=first.edge==='top'||first.edge==='bottom'
    const n=Math.min(...feeds.map(x=>x.continuation.copies))
    el.append(node('b',(vertical?'竖直每 '+r.height:'水平每 '+r.width)+' 格拼接 · 理论共供 '+n+' 座（含本座）'),
      feeds.map(v=>label(v.item)+' '+sides[v.edge]+'进'+sides[v.continuation.edge]+'出 · 满带 '+fmt(v.continuation.capacity)+'/s · 本座 '+fmt(v.required_rate)+'/s · 剩余 '+fmt(v.continuation.remaining)+'/s').join('　'))
  }else{
    const control=r.reserves.map(v=>label(v.fluid)+' 保留 '+fmt(v.minimum)).join('、')
    el.append(node('b',r.ports.filter(v=>v.role==='input').length+' 个入口 · '+r.branches+' 处分流'),
      (control?control+'　':'')+totals({...r.targets,...Object.fromEntries(Object.entries(r.services||{}).map(([k,v])=>[k,v.planned]))})+(profile?'　·　'+profile.unique_layouts+' 个不同可行布局　·　编译 '+fmt(profile.total_ms)+' ms':''))
  }
}
function setView(key){
  const physical=key==='physical'
  $('physical').setAttribute('aria-pressed',String(physical))
  $('graph').setAttribute('aria-pressed',String(!physical))
  $('gridOption').hidden=$('highlight').hidden=!physical
  if(physical)board.physical(state.plan,state.view.layout,state.result.summary)
  else board.graph(state.plan)
  board.decorate($('power').checked,$('highlight').value)
}
async function resultView(r){
  const view=await api('view',{result_id:r.result_id})
  // Keep the exact signed text for file export. JavaScript would rewrite 1.0 as 1.
  view.design=JSON.parse(view.document)
  if(view.result_id!==r.result_id||view.design.verification.result.sig!==r.summary.sig)throw Error('布局与当前结果不符')
  return view
}
function showMaterials(view){
  const materials=[...new Set(view.layout.paths.map(v=>v.key))].sort()
  const labels=[['','全部物料']]
  if(view.layout.startup.length)labels.push(['@startup','定位启动投料'])
  options($('highlight'),labels.concat(materials.map(k=>[k,label(k)])),'')
  $('power').checked=false
}
async function importPlan(text,example=false){
  state.attempt={op:'prepare'}
  let source
  try{source=JSON.parse(text)}catch{throw Error('计划文件不是有效的 JSON，请核对文件内容。')}
  state.attempt.source=source
  const signed=source?.schema==='factorycc.synthesis.v1'
  const plan=await api('prepare',{document:text})
  const result=plan.restored||null
  const view=result?await resultView(result):null
  Object.assign(state,{source:signed?source.production:source,raw:signed?null:text,plan,job:null,result,view,edited:false,example})
  $('toast').hidden=true
  $('title').textContent=productName(plan)
  $('title').title=plan.name
  $('highlight').replaceChildren();$('power').checked=false
  if(view)showMaterials(view)
  fill();figures();setView(view?'physical':'graph');openTab('layout');showSummary()
}
function showProgress(r){
  const g=r.progress
  const title=node('b','计算中 · '+(r.elapsed_ms/1000).toFixed(1)+' 秒','computing')
  const summary=$('summary')
  summary.replaceChildren(title,r.stage)
  if(g){
    const detail=node('span',' · 已试排 '+g.attempts+' 次 · 搜索完成 '+g.completed+'/'+g.batches+' 批')
    detail.title='每种设备组合在所属起点每轮搜索算一批。同一起点的多种组合共用本轮上限。成对排布另计，搜索后还要复核蓝图。'
    summary.append(detail)
  }
}
async function submit(verify){
  const old=state.result
  state.attempt={op:verify?'verify':'compile',source:verify?state.view.design.production:state.source}
  const task=verify?{result_id:old.result_id}:{snapshot_id:state.plan.snapshot_id,settings:settings()}
  task.accept=$('accept').value
  Object.assign(state.attempt,{settings:task.settings,accept:task.accept})
  const started=performance.now()
  $('summary').textContent='正在提交…'
  const job=await api(verify?'verify':'compile',task)
  if(verify){old.rechecking=true;figures()}
  state.job=job.job_id
  if(!verify&&old){
    Object.assign(state,{result:null,view:null,edited:false})
    setView('graph');figures();lock(true)
  }
  let r
  while(true){
    r=await api('status',{job_id:job.job_id})
    if(r.job_id!==state.job)throw Error('结果与当前任务不匹配')
    if(r.state==='failed')throw Object.assign(Error(r.error),{diagnostic:r.diagnostic})
    if(r.state==='done')break
    showProgress(r)
    await new Promise(resolve=>setTimeout(resolve,performance.now()-started<1000?80:350))
  }
  if(r.summary.sig!==r.assessment.attempts.at(-1).sig||r.assessment.mode!==task.accept||(r.assessment.passed&&r.assessment.accepted!==r.summary.sig))throw Error('复核记录与蓝图不一致')
  if(verify){
    if(r.result_id!==old.result_id||r.summary.sig!==old.summary.sig)throw Error('复核对象与原方案不一致')
  }else{
    $('summary').textContent='正在读取蓝图 · '+r.summary.entities+' 个实体'
    const view=await resultView(r)
    Object.assign(state,{view,edited:false})
    showMaterials(view)
  }
  state.result=r
  if(!r.assessment.passed)showError({diagnostic:r.diagnostic,message:'验收未通过'},r.assessment)
  figures();showSummary()
  if(!verify)setView('physical')
  if(verify||!r.assessment.passed)report()
}
function dialog(title,...items){
  $('dialogTitle').textContent=title
  $('details').replaceChildren(...items)
  $('dialog').showModal()
}
function table(heads,rows){
  const t=node('table')
  for(const [i,row] of [heads,...rows].entries()){
    const tr=node('tr')
    for(const val of row)tr.append(node(i?'td':'th',String(val)))
    t.append(tr)
  }
  return t
}
const labor=(c,variable=false)=>!c.captured||!Object.keys(c.raw).length?'未估价':
  fmt((variable?c.variable_us:c.total_us)/1e6)+' 秒'
const reasons={no_catalog:'快照缺少建造配方',no_placement:'缺少放置物品',quality:'品质未估价',no_supply:'本星球无可用配方或采集路径'}
function constructionReport(r,nodes){
  const c=r.construction,b=r.selection,p=r.rated_power
  const modes={none:'无信号',minimal:'最少信号',auto:'自动',strong:'强控制'}
  nodes.push(node('p','信号网络 · '+modes[r.signals.mode]+' · 红绿线 '+r.signals.links+' 条'))
  nodes.push(node('h3','综合推荐'),
    node('p','主体 '+fmt(r.body_area)+' 格 · 布局用料 '+labor(c,true)+' · 全厂已估 '+labor(c)))
  if(b?.cost_loss!=null)nodes.push(node('p','与本次可行方案的单项最低值相比，主体面积多 '+fmt(100*b.area_loss)+'%，布局用料工时多 '+fmt(100*b.cost_loss)+'%。按两项中较大的相对差距择优。','note'))
  else if(b)nodes.push(node('p',c.captured?'候选用料缺少可比较的工时，只比较主体面积。':'快照缺少建造配方，无法比较工时。请从游戏重新导出。','note'))
  nodes.push(node('p','电力设备额定合计 '+fmt(p.watts/1e6)+' MW · 机器 '+fmt(p.machines/1e6)+' MW · 插件塔 '+fmt(p.beacons/1e6)+' MW · 物流与控制 '+fmt(p.logistics/1e6)+' MW'),
    node('p','额定负载单列，未折入工时。'+(p.unrated?'缺少 '+p.unrated+' 个控制器的功率。':''),'note'))
  if(c.captured)nodes.push(node('p','按 '+label(c.planet)+' 可用配方和标准采集设备计算，单位为设备工作秒。布局用料包含插件塔、塔内插件、进出料和电网。'+
    (r.beacons?.joint?'联合优化还计入机器和机内插件。':'机器与机内插件仅计入全厂清单。'),'note'))
  if(c.unpriced.length)nodes.push(node('h3','未估价 · '+c.unpriced.length+' 种'),
    table(['物品','品质','数量','原因'],c.unpriced.map(v=>[label(v.name),v.quality,v.count,reasons[v.reason]])))
  for(const [title,head,rows] of [
    ['基础资源',['原料','预计用量'],Object.entries(c.raw).map(([k,v])=>[label(k.slice(k.indexOf('/')+1)),fmt(v)])],
    ['标准采集工时',['来源','设备','工作秒'],c.sources.map(v=>[label(v.source.split('/').slice(2).join('/')),label(v.device),fmt(v.seconds)])],
    ['建造清单',['物品','品质','数量'],c.items.map(v=>[label(v.name),v.quality,v.count])]
  ]){
    if(!rows.length)continue
    const section=node('details')
    section.append(node('summary',title+' · '+rows.length+' 项'),table(head,rows))
    nodes.push(section)
  }
}
function report(){
  const r=state.result.summary,profile=state.view.profile,assessment=state.result.assessment
  const last=assessment.attempts.at(-1),stats=last.static
  const author=state.view.design.compiler
  const nodes=[node('p',(assessment.passed?'通过 · ':'未通过 · ')+modeName[assessment.mode]+' · '+fmt(assessment.elapsed_ms)+' ms'),
    node('p','编译构建 '+(author?.build||'未记录')+' · 复核构建 '+assessment.compiler.build,'note'),
    table(['对外输出','目标 / 秒','副产物 / 秒','合计核对 / 秒'],Object.entries(r.targets).map(([name,q])=>{const extra=r.surplus?.[name]||0;return [label(name),fmt(q-extra),fmt(extra),fmt(stats.outputs[name])]})),
    node('p','按装机负载逐台核对配方、燃料、供需与实际供货路径。最大流量残差 '+stats.max_residual.toExponential(2)+'/s。','note')]
  if(r.input_limits)nodes.push(table(['原料','设计用量 / 秒','指定上限 / 秒'],
    Object.entries(r.inputs).map(([name,q])=>[label(name),fmt(q),Object.hasOwn(r.input_limits,name)?fmt(r.input_limits[name]):'不限'])))
  if(r.services){
    nodes.push(table(['设备交付','计划','实装额定'],Object.entries(r.services).map(([k,v])=>[label(k),rate(v.planned,k),rate(v.installed,k)])))
    if(r.services['custom-electric-power'])nodes.push(node('p','发电功率为发电机额定总和。电动机械臂需要启动供电，实际发电量取决于燃料、蒸汽和电网负载。','note'))
    if(keys(r.services).some(k=>k.startsWith('custom-research-')))nodes.push(node('p','请选择相应研究周期和科技包的科技。研究点随研究进度交付，实际耗包取决于当前科技。','note'))
  }
  if(r.fluid_networks?.length){
    nodes.push(node('h3','流体网络'),table(['物料','设备数','直接接触','供给 / 秒','需求 / 秒'],
      r.fluid_networks.map(t=>[label(t.key),t.machines.length,t.direct,fmt(t.supply),fmt(t.demand)])))
  }
  if(r.freshness){
    nodes.push(node('h3','保质期与等待'),node('p','按已安装的输送路径、机械臂和批量估算。满带停留时间用于评估积压。停机和下游堵塞会增加损耗。','note'))
    for(const [key,t] of Object.entries(r.freshness)){
      const percent=v=>fmt(100*v)+'%'
      nodes.push(node('h4',label(key)+(t.conditional?' · 未填入口按满鲜估算':'')))
      nodes.push(node('p','起点 '+percent(t.start)+'，抵达 '+percent(t.arrival)+'，剩余 '+fmt(t.remaining_seconds)+' 秒。运输 '+fmt(t.travel_seconds)+' 秒，批量等待 '+fmt(t.waiting_seconds)+' 秒，满带约 '+fmt(t.full_belt_seconds)+' 秒。'))
      if(t.controls?.length)nodes.push(table(['按需生产设备编号','读带位置编号','低于此库存时开机'],t.controls.map(c=>[c.machine,c.reader,c.below])))
      const q=t.research
      if(q){
        nodes.push(node('p','研究目标折合满鲜 '+fmt(q.equivalent_rate)+' 个/秒。当前供料需求 '+fmt(q.required_rate)+' 个/秒，入口最低新鲜度 '+percent(q.minimum_entry)+'。'))
        nodes.push(table(['入口新鲜度','需要供给 / 秒','当前运力与上限'],q.curve.map(x=>[percent(x.entry),x.required_rate?fmt(x.required_rate):'抵达前过期',x.feasible?'可满足':'不足'])))
      }
    }
    if(r.cleanup?.length)nodes.push(node('p','清理口需保持畅通，过期物品不计入计划交付。'),table(['清理物','出口','行','列'],r.cleanup.map(q=>[label(q.item),sides[q.edge],q.row,q.column])))
  }
  if(r.variability){
    const v=r.variability,seconds=q=>q==null?'—':fmt(q)+' 秒'
    nodes.push(node('h3','随机产出与库存 · '+v.seconds+' 秒'),
      node('p','按规划速度连续生产，计算产出总量的标准差。平均供需相等时，有限缓存仍有断料和积压风险。','note'),
      table(['物料','产量标准差','可用库存上限','持续最低产量下从满到空','持续最高产量下从空到满'],
        Object.entries(v.materials).map(([k,t])=>[label(k),fmt(t.deviation),fmt(t.buffer),seconds(t.empty_from_full_seconds),seconds(t.full_from_empty_seconds)])),
      node('p','按停料阈值、箱容量或带位估算。两种极端情况仅用于比较，冷启动没有预填库存。','note'))
    for(const t of v.covariance)nodes.push(node('p',label(t.a)+' 与 '+label(t.b)+' 每次常规完工的协方差为 '+fmt(t.normal)+'。'))
  }
  if(r.simulation){
    const t=r.simulation,u=r.runtime_selection
    nodes.push(node('h3','离散事件模拟 · '+t.seconds+' 秒'),
      node('p',t.machines+' 台设备，种子 '+t.seed+'，'+t.events+' 个事件。'+(t.requires_charge?'仅投入声明的启动量。':'从空线启动。')+
        '按物料汇总库存和在途量，假定清理口畅通。样本不能替代实机验收。','note'))
    if(t.truncated)nodes.push(node('p','达到事件上限，已排除未跑完的样本。计划 '+t.requested+' 次，完成 '+t.trials+' 次。'))
    if(t.first_batch_seconds!=null)nodes.push(node('p','自动积累首批原料平均用时 '+fmt(t.first_batch_seconds)+' 秒。'))
    nodes.push(node('p',t.steady+' / '+t.trials+' 次进入持续观察'+(t.ramp_seconds!=null?'，平均准备时间 '+fmt(t.ramp_seconds)+' 秒。':'。')+
      (t.steady<t.trials?'其余样本在 '+fmt(t.cold_limit)+' 秒内未完成启动。':'')))
    if(t.steady)nodes.push(node('p','有断料 '+t.shortage+' 次，堵料 '+t.blocked+' 次，过期 '+t.spoiled+' 次。发生恢复 '+t.recovered+' 次，结束时仍有等待 '+t.pending+' 次。均按样本计。'),
      table(['物料','断料样本','堵料样本','最长等待（秒）','峰值库存','模拟交付 / 秒'],
        Object.entries(t.materials).map(([k,v])=>[label(k),v.shortage,v.blocked,fmt(v.longest_seconds),fmt(v.peak),v.delivered_per_second==null?'—':fmt(v.delivered_per_second)])))
    if(t.restart)nodes.push(node('p','另测暂停取料 '+fmt(t.restart.pause_seconds)+' 秒。'+
      (t.restart.truncated?'未完成恢复观察。':'过期约 '+fmt(t.restart.expired)+' 件，恢复需求后'+(t.restart.restarted?'已重新取料。':'未观察到全部恢复。'))))
    if(u)nodes.push(node('p','复核 '+u.compared.length+' 个候选。'+(u.changed?'按启动和库存表现调整了推荐。':'保留面积和工时综合推荐。'),'note'))
  }
  constructionReport(r,nodes)
  if(r.retention?.length){
    nodes.push(node('h3','厂内优先'),table(['物料','读数位置','保留量','外排条件'],r.retention.map(v=>[
      label(v.material),'第 '+v.row+' 行，第 '+v.column+' 列',v.open_above?fmt(v.minimum):'—',
      v.growth?'每累计 '+v.growth.period+' 次完工可提前供应一手，库存高于 '+fmt(v.open_above||v.consume_above)+' 后放开供应':
      v.open_above?'库存 > '+fmt(v.open_above):'回收优先，按需补料'])))
    for(const v of r.retention){
      if(v.belt_reader)nodes.push(node('p',label(v.material)+' 回流带末端的机器先启动，其余 '+v.stages.length+' 台按箱内和带上库存依次取料。','note'))
      if(v.accumulation){
        const a=v.accumulation
        nodes.push(node('p','自动积累 '+label(a.material)+' × '+a.batch+'。目标 '+(100*a.target).toFixed(6)+'%，'+a.rolls+
          ' 次抽取内攒够的概率为 '+(100*a.success).toFixed(6)+'%。为 '+label(v.material)+' 预留至少 '+a.required+' 件空间，共 '+v.boxes.length+' 个缓冲箱。','note'))
      }
      if(v.stop_at)nodes.push(node('p',label(v.material)+' 库存达到 '+fmt(v.stop_at)+' 时停止补料，降到该值以下自动恢复。','note'))
    }
  }
  if(r.surplus_output){
    nodes.push(node('h3','副产物集中外排 · '+(r.surplus_output==='top-right'?'右上角':'右下角')),
      table(['物料','出料边','行','列','出口流量 / 秒'],r.ports.filter(v=>v.surplus).map(v=>[
        label(v.item)+(v.combined?'（含成品）':''),sides[v.edge],v.row,v.column,fmt(v.required_rate)])),
      node('p','请按出口流量持续接收，避免副产物堵塞生产线。','note'))
  }
  if(r.beacons){
    const b=r.beacons
    nodes.push(node('h3','插件塔覆盖'),
      node('p',b.count+' 座插件塔 · '+b.modules+' 个塔内插件 · '+b.tiles+' 格 · '+fmt(b.watts/1e6)+' MW'),
      node('p',b.machines+' 台设备共受 '+b.connections+' 次影响，每座塔平均服务 '+fmt(b.average)+' 台，最多 '+b.maximum+' 台。点击布局中的插件塔或机器可查看对应关系。','note'),
      table(['工序','规划台数与覆盖','实际覆盖分布','计划批/分','可用批/分'],b.lines.map(line=>[label(line.recipe),line.planned_machines+' 台 × '+line.reference+' 塔',
        line.coverage.map(c=>c.hits+' 塔 × '+c.machines+' 台').join('、'),fmt(line.planned*60),fmt(line.capacity*60)])))
  }
  if(stats.expected_products.length)nodes.push(node('p',stats.expected_products.map(label).join('、')+' 产量有波动，静态复核按长期平均值计算。','note'))
  if(assessment.mode==='static')nodes.push(node('p','仅核对稳态生产合同。启动、堵塞与库存波动需要实测。','note'))
  const ports=r.ports.filter(v=>v.role==='input')
  for(const v of r.input_balance||[])nodes.push(node('p',label(v.material)+' · '+v.count+' 口均分，每口计划 '+fmt(v.per_port)+' /s，计划最大偏差 '+fmt(v.max_deviation)+' /s'+
    (v.measured_deviation!=null?'，实测最大偏差 '+fmt(v.measured_deviation)+' /s':'')+'。'))
  const metered=ports.some(v=>v.measured_rate!=null)
  const side=v=>sides[v.edge]+(v.row?(['left','right'].includes(v.edge)?' · 第 '+v.row+' 行':' · 第 '+v.column+' 列'):'')
  if(ports.length)nodes.push(node('h3','原料入口'),table(['原料','进料边','计划 / 秒',...(metered?['实测 / 秒']:[]),'单带运量','续接'],
    ports.map(v=>[label(v.item),side(v),fmt(v.required_rate),...(metered?[v.measured_rate!=null?fmt(v.measured_rate):'—']:[]),v.capacity?fmt(v.capacity):'管道',
      v.continuation?sides[v.continuation.edge]+'出 · '+v.continuation.copies+' 座':'—'])))
  if(r.adjustable_arms)nodes.push(node('p','可调机械臂 '+r.adjustable_arms+' 只，转角 ≤90° 的有 '+r.arms_le_90+' 只，其中 ≤45° 的有 '+r.arms_le_45+' 只。'))
  if(r.direct_transfers){
    const d=r.direct_transfers
    nodes.push(node('p','机器直插 '+d.count+' 只，转角 ≤90° 的有 '+d.le_90+' 只，计划合计 '+fmt(d.rate)+' 件/s。'))
  }
  if(r.startup?.length){
    nodes.push(node('h3','一次性启动投料'))
    const boxes=new Map()
    for(const v of r.startup){
      if(v.kind==='fluid'){
        nodes.push(node('p',label(v.material)+' · 顶边左起第 '+v.column+' 格，'+fmt(v.temperature)+' °C。罐内达到 '+v.threshold+' 后停泵，含 '+fmt(v.margin)+' 余量。实际投料还包括管网与机器存量。停泵后请断开外源。'))
      }else{
        const key=v.material+'/'+v.count
        if(!boxes.has(key))boxes.set(key,{...v,n:0})
        boxes.get(key).n++
      }
    }
    const net=r.startup_network
    const location=v=>'第 '+v.column+' 列、第 '+v.row+' 行'
    if(net){
      nodes.push(node('p','蓝图自带 '+net.roboports.length+' 座机器人指令平台。按左上角起算，在'+location(net)+'的被动供货箱放入下列启动料，在'+location(net.robot_entry)+'的平台放入 '+net.robots+' 架物流机器人。'))
      nodes.push(node('p','无需厂外物流覆盖。如需保持独立，请让本厂物流区与其他物流网分开。','note'))
    }
    for(const v of boxes.values()){
      const total=v.count*v.n
      const action=v.mode==='request'?'集中供货箱共放 '+total+' 件，自动配送到 '+v.n+' 个申请箱。':
        v.n===1?'左上角起算，'+location(v)+'的木箱放 '+total+' 件。':
        v.n+' 个木箱，每箱 '+v.count+' 件，共 '+total+' 件。用「定位启动投料」查看各箱。'
      nodes.push(node('p',label(v.material)+' · '+action+startupReason(v)))
    }
  }
  if(r.reserves.length)nodes.push(node('h3','库存反馈'),...r.reserves.map(v=>node('p',
    label(v.fluid)+' · 读数高于 '+fmt(v.minimum)+' 时允许 '+v.consumers.length+' 台设备消耗余量'+
    (v.meters?.length?'，其中 '+v.meters.length+' 台还按计划加工速率取料。':''))))
  const branches=r.branch_flows.map(b=>[label(b.key),b.splitter,fmt(b.incoming),fmt(b.rate),fmt(b.onward)])
  if(branches.length)nodes.push(node('h3','分流器负载 / 秒'),table(['物料','实体','流入','优先支路','继续供给'],branches))
  if(assessment.mode!=='static'&&last[assessment.mode]){
    nodes.push(node('h3',modeName[assessment.mode]))
    for(const [i,v] of assessment.attempts.entries()){
      nodes.push(node('p','第 '+(i+1)+' 次 · 主体 '+v.body_area+' 格 · '+(v[assessment.mode]?.passed?'通过':'未通过')))
      for(const text of [...(v[assessment.mode]?.errors||[]),...(v.control?.errors||[])])nodes.push(node('p',text))
    }
    if(last[assessment.mode].windows)nodes.push(table(['窗口','产品','净产 / 秒','交付 / 秒'],last[assessment.mode].windows.flatMap((v,i)=>keys(r.targets).map(k=>[i+1,label(k),fmt(v.net_manufactured?.[k]||0),fmt(v.delivered?.[k]||0)]))))
  }
  const grid=r.power
  const actual=fmt(r.body_span[0]/r.body_span[1])
  const requested=r.shape?.target
  const sh=requested?'目标 '+fmt(requested)+' ∶ 1，'+(r.shape.band?'超出首选比例区间':'位于首选比例区间'):'自动紧凑'
  nodes.push(node('h3','实际外形'),node('p','主体 '+r.body_span.join(' × ')+' · '+fmt(r.body_area)+' 格 · 宽高比 '+actual+' ∶ 1'+(r.shape?'　'+sh:'')))
  nodes.push(node('p','完整蓝图 '+r.width+' × '+r.height+' · '+fmt(r.area)+' 格 · '+fmt(r.entities)+' 个实体'))
  nodes.push(node('p','全部实体外框 '+r.occupied.join(' × ')+'，生产物流区 '+r.material_span.join(' × ')+'。主体不计物品入口专用地下带对及其标识，建造清单和拼接仍含入口。','note'))
  nodes.push(node('h3',profile?'联合优化':'保存的设计'),node('p','供电设施 '+grid.poles+' 个。'))
  if(profile)nodes.push(node('p',profile.partitions+' 种分组，'+profile.structures+' 种结构。试排 '+profile.attempts+' 次，静态复核通过 '+profile.feasible_seen+' 次，得到 '+profile.unique_layouts+' 个不同布局。共收录 '+profile.valid+' 个候选。'))
  if(profile?.paired_attempts)nodes.push(node('p','其中成对排布试排 '+profile.paired_attempts+' 次，收录 '+profile.paired_valid+' 个候选。成对排布按完整组合枚举，单独计数。'))
  if(profile?.equipment_limited)nodes.push(node('p','搜索预算内还有未试排的设备或机数组合。'))
  if(profile?.allocation){
    const a=profile.allocation,c=profile.config
    nodes.push(node('p',(c.mode==='auto'?'自动':'手动')+' · '+a.budget+' 次预算 · '+c.workers+' 个线程 · 每组上限 '+r.profile.limit+' 台 · 种子 '+c.seed))
    nodes.push(table(['轮次','各起点额度','试排 / 通过','耗时','依据'],a.rounds.map(t=>[t.round,t.limits.join(' / '),t.attempts+' / '+t.verified,fmt(t.elapsed_ms)+' ms',t.reason+(t.stop?'。'+t.stop:'')])))
  }
  if(profile){
    const b=profile.branches
    nodes.push(node('p','分组搜索中，'+b.sampled+' 个分支达到样本要求，'+b.incomplete+' 个未达到。'+b.scanned+' 个分支扫完了当前机位的一格平移和旋转，'+b.budget_limited+' 个用尽了分配的预算。'))
  }
  if(grid.installed)nodes.push(node('p',Object.entries(grid.installed).map(([k,n])=>label(k)+' × '+n).join('、')))
  if(r.exchange)nodes.push(node('p','联合改线试探 '+r.exchange.probes+' 次，接受 '+r.exchange.accepted+' 次。'))
  if(profile){
    const config=profile.config
    nodes.push(node('h3','编译耗时'),node('p',fmt(profile.total_ms)+' ms · 物理搜索 '+fmt(profile.native_ms)+' ms · '+guideName[config.guide]))
    if(profile.guide_jobs)nodes.push(node('p',profile.guide_jobs+' 组反向距离，剪除 '+profile.guide_prunes+' 条不可行连接。'))
  }
  nodes.push(node('p','实体签名 '+r.sig,'note'))
  dialog(state.result.rechecking?'上次验收报告 · 本次复核未完成':'验收报告',...nodes)
}
async function blueprint(){
  if(!deliverable())throw Error('请在复核通过后取图')
  const result_id=state.result.result_id
  const reply=await api('blueprint',{result_id})
  if(reply.result_id!==result_id||!reply.code.startsWith('0'))throw Error('蓝图与本次结果不一致')
  return reply.code
}
function download(text,ext,name=$('title').textContent){
  const a=node('a')
  const url=URL.createObjectURL(new Blob([text],{type:ext.endsWith('txt')?'text/plain':'application/json'}))
  a.href=url;a.download=name.replace(/[\\/:*?"<>|]/g,'_')+'-FCC-'+client.build+ext
  a.click();setTimeout(()=>URL.revokeObjectURL(url),4000)
}
function save(){
  const list=[['导入的生产计划','.input.json',state.raw?()=>state.raw:state.source]]
  if(state.result){
    if(deliverable())list.push(['蓝图字符串','.txt',blueprint])
    list.push(['生产 IR','.production.json',state.view.design.production],['可重放的物理设计','.synthesis.json',()=>state.view.document],
      [state.result.rechecking?'上次验收记录 · 本次未完成':'验收与搜索记录','.assessment.json',{...state.result.assessment,summary:state.result.summary,profile:state.view.profile,frontier:state.view.frontier,rechecking:state.result.rechecking}])
  }
  dialog('导出到本机',...list.map(([title,ext,get])=>{
    const b=action(title,()=>{ $('dialog').close();guard(async()=>download(typeof get==='function'?await get():JSON.stringify(get,null,2),ext)) })
    b.append(node('small',ext));return b
  }))
}
async function read(file){
  if(!file)throw Error('请选择计划文件')
  if(file.size>64*1024*1024)throw Error('超过 64 MiB 文件上限')
  const text=(await file.text()).replace(/^\uFEFF/,'')
  await importPlan(text)
}
function change(){
  if(!state.plan)return
  if(state.result)state.edited=true
  refresh();lock(state.busy);figures();showSummary();message()
}
for(const [id,[name,lo,hi]] of Object.entries(bounds))$(id==='workers'?'cpuBudget':'budgets').append(numeric(name,lo,hi,id))
for(const [key,name,w,h] of shapeList){
  const b=action(name,()=>{setShape(key);change()})
  const shape=node('span'),icon=node('i')
  shape.style.width=Math.round(18*Math.sqrt(w/h))+'px';shape.style.height=Math.round(18*Math.sqrt(h/w))+'px'
  icon.append(shape);b.prepend(icon);b.dataset.name=key;$('shapes').append(b)
}
$('ratio').oninput=()=>setShape(shapeList[+$('ratio').value][0])
$('auto').onclick=()=>{setShape('auto');change()}
$('settings').oninput=change
$('settings').addEventListener('invalid',e=>{const section=e.target.closest('fieldset > section');if(section)openTab(section.id)},true)
$('settings').onsubmit=e=>{e.preventDefault();guard(()=>submit(false))}
$('accept').onchange=()=>lock(state.busy)
$('reset').onclick=()=>{fill();change();notify('已还原导入时的编译设置')}
$('tabs').onclick=e=>{if(e.target.dataset.tab)openTab(e.target.dataset.tab)}
$('physical').onclick=()=>setView('physical')
$('graph').onclick=()=>setView('graph')
$('less').onclick=()=>board.zoom(.8)
$('more').onclick=()=>board.zoom(1.25)
$('fit').onclick=()=>board.fit()
$('power').oninput=$('highlight').onchange=()=>board.decorate($('power').checked,$('highlight').value)
$('verify').onclick=()=>guard(()=>submit(true))
$('report').onclick=report
$('copy').onclick=()=>guard(async()=>{await navigator.clipboard.writeText(await blueprint());notify('蓝图已复制，可在游戏中导入')})
$('save').onclick=save
$('close').onclick=()=>$('dialog').close()
$('help').onclick=()=>dialog('在本机编译蓝图',
  node('p','导入 Factory Planner 实测快照或 FactoryCC 生产 IR。拖入已保存的物理设计即重放并复核原布局。再次点击编译会从生产计划重新搜索。'),
  node('p','在「进料」中为每种原料选边。贯通带会保留入口速度，按整厂间距拼接时，每座仍需独立供电并收取成品。'),
  node('p','选择「编译蓝图」，通过复核后可复制或导出。使用鼠标滚轮缩放、拖动平移，按 0 适应画布。'),
  node('p','网页与求解器均在本地运行。已采集的计划可以离线编译，无需启动游戏。FB 实测需单独配置评测环境。有启动投料的计划使用冷启动。'))
$('open').onclick=()=>$('file').click()
$('file').onchange=()=>{const f=$('file').files[0];$('file').value='';if(f)guard(()=>read(f))}
const example=async()=>importPlan(await (await fetch('/example.json')).text(),true)
$('sample').onclick=()=>guard(example)
window.addEventListener('dragover',e=>{e.preventDefault();if(!state.busy)$('drop').hidden=false})
window.addEventListener('dragleave',e=>{if(!e.relatedTarget)$('drop').hidden=true})
window.addEventListener('drop',e=>{e.preventDefault();$('drop').hidden=true;if(!state.busy)guard(()=>read(e.dataTransfer.files[0]))})
guard(async()=>{
  state.cap=await api('hello',{web_version:client.build})
  state.session=state.cap.session
  $('backend').textContent='本机服务已连接 · C++ '+state.cap.version;$('backend').classList.add('live')
  $('backend').title='FactoryCC '+state.cap.build+'\n'+state.cap.commit
  await example()
})
