import {locale,tr,localizePage} from './locale.js'
import {Board,label,fmt,sides,rate} from './drawing.js'
import {blueprintLibrary} from './history.js'

localizePage()
const requiredOps=['prepare','compile','status','verify','blueprint','disconnect','view','history','history_view']
const client={api:@api@,version:'@display@',release:'@RELEASE@',build:'@build@',commit:'@commit@'}
const $=id=>document.getElementById(id)
const state={session:'',plan:null,source:null,job:null,result:null,view:null,edited:false,busy:false}
const board=new Board($('canvas'),$('hover'),$('legend'),$('fit'))
const categories={belts:tr('传送带与地下带','Belts and underground belts'),arms:tr('机械臂','Inserters'),poles:tr('供电设施','Power supply'),pipes:tr('地上管道','Pipes'),buried_pipes:tr('地下管道','Pipes to ground'),tanks:tr('可读储罐','Monitored tanks'),buffers:tr('中转与缓冲箱','Transfer and buffer chests'),pumps:tr('泵','Pumps'),chests:tr('成品箱','Output chests')}
const multiple=new Set(['belts','arms','poles','buffers'])
const shapeList=[['tall',tr('瘦高','Slim'),1,2],['portrait',tr('偏高','Tall'),2,3],['square',tr('正方','Square'),1,1],['landscape',tr('偏宽','Wide'),3,2],['wide',tr('矮胖','Flat'),2,1]]
const bounds={seed:[tr('随机种子','Seed'),0,2147483647],workers:[tr('线程数','Threads'),1,16],islands:[tr('独立起点','Starts'),1,64],rounds:[tr('迭代轮次','Rounds'),0,32],samples:[tr('每轮样本','Samples/round'),2,32],passes:[tr('内循环上限','Inner limit'),1,512]}
const opposite={left:'right',right:'left',top:'bottom',bottom:'top'}
const edgeMode={left:tr('从左侧进料','From left'),top:tr('从上侧进料','From top'),right:tr('从右侧进料','From right'),bottom:tr('从下侧进料','From bottom')}
const modeName={static:tr('静态复核','Static check'),warm:tr('静态 + FB 热启动','Static + FB warm start'),cold:tr('静态 + FB 冷启动','Static + FB cold start')}
const guideName={off:tr('关闭','Off'),cpu:tr('CPU 反向距离','CPU reverse distance'),cuda:tr('CUDA 反向距离','CUDA reverse distance')}
const keys=o=>Object.keys(o||{})
const count=(n,zh,one,many=one+'s')=>fmt(n)+tr(zh,' '+(n===1?one:many))
function startupReason(v){
  const blocked=new Map((v.blocked_sources||[]).map(b=>[b.stock,b.stop_at]))
  if(!blocked.size)return ''
  const stocks=[...blocked].map(([stock,level])=>label(stock)+tr(' 库存达到',' reaches')+(level?' '+level:tr('上限',' its limit'))).join(tr('或',' or '))
  return tr(' ',' When ')+stocks+tr(' 时会暂停联产，首批原料可能攒不齐。请按标记投料一次。',', joint production stops and startup may stall. Add the marked charge once.')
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
function message(text='',notice=false){
  const panel=$('message')
  panel.hidden=!text;panel.textContent=text;panel.classList.toggle('notice',notice)
}
function showError(error,assessment){
  const ctx=state.attempt||{}
  const d=error.diagnostic||{id:'FCC-W-'+crypto.randomUUID().slice(0,12),operation:ctx.op||'web',
    stage:ctx.op==='prepare'?tr('读取计划文件','Reading plan file'):tr('网页操作','Web action'),code:'web.failed',error:error.message,source:'web',utc:new Date().toISOString()}
  message((d.title||d.stage)+' · '+d.error,!!d.title)
  const save=action(tr('导出诊断报告','Export diagnostic report'),()=>{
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
  save.title=tr('包含可用的生产快照、Mod 清单与编译设置。去除工厂名、备注和附带蓝图。只下载到本机。','Includes available snapshot, mod list and settings. Factory names, notes and blueprints are removed. Downloads locally only.')
  $('message').append(node('small',d.id),save)
  const inputs=inletPlans(d.context?.details?.diagnostics)
  if(inputs)$('message').append(inputs)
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
  $('compare').disabled=busy||!state.view
  $('history').disabled=busy||!state.session
}
async function api(op,payload={},id=crypto.randomUUID()){
  const reply=await fetch('/api',{method:'POST',headers:{'Content-Type':'application/json','Accept-Language':locale},
    body:JSON.stringify({v:1,player:1,session:state.session,request:id,body:{op,...payload}})})
  const response=await reply.json()
  if(op==='hello'&&response.api!==client.api&&(response.ok||response.version||response.kind==='api')){
    const reason=tr('接口不兼容，请刷新网页。后端 API ','Incompatible API. Refresh the page. Backend API ')+(response.api??'—')+
      tr('，网页 API ',', web API ')+client.api
    $('backend').textContent=tr('接口不兼容','Incompatible API')
    throw Object.assign(Error(reason),{diagnostic:response.diagnostic&&{...response.diagnostic,error:reason}})
  }
  if(!response.ok){
    if(response.kind==='session'){
      state.session='';$('backend').textContent=tr('连接已过期 · 刷新后重新导入','Session expired · Refresh and reimport');$('backend').classList.remove('live')
    }
    throw Object.assign(Error(response.error||tr('请求失败','Request failed')),{diagnostic:response.diagnostic})
  }
  if(op==='hello'){
    for(const [list,needs] of [[response.operations,requiredOps],[response.accepts,['static']],[response.guides,['off','cpu']]]){
      for(const k of needs)if(!Array.isArray(list)||!list.includes(k))
        throw Error(tr('后端缺少必要能力 ','Backend lacks required capability ')+k)
    }
    if(!response.session||!response.build)throw Error(tr('握手信息不完整','Incomplete handshake'))
    response.accepts=Object.keys(modeName).filter(k=>response.accepts.includes(k))
    response.guides=Object.keys(guideName).filter(k=>response.guides.includes(k))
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
  const text=index<0?tr('自动选择紧凑外形，保留进料方向。','Choose a compact layout automatically while respecting inlet directions.'):
    shapeList[index][1]+tr(' · 目标宽高比 ',' · Target aspect ratio ')+shapeList[index].slice(2).join(' ∶ ')
  $('ratioHint').textContent=text;slider.setAttribute('aria-valuetext',text)
}
function showInputs(plan,s){
  const risk=$('accumulation')
  risk.replaceChildren()
  if(s.reliability!==undefined){
    const row=numeric(tr('冷启动成功概率（%）','Cold start success (%)'),0,100,'reliability')
    row.lastChild.step='any'
    row.lastChild.value=+(s.reliability*100).toPrecision(14)
    risk.append(row)
    for(const [stock,v] of Object.entries(plan.accumulation))risk.append(node('p',
      tr('自动积累 ','Auto-accumulate ')+label(v.material)+' × '+v.batch+tr('。初始设置 ','. At the initial setting of ')+Number((100*v.target).toPrecision(12))+
      tr('% 时为 ','%, reserve space for ')+label(stock)+tr(' 预留至少 ',' · at least ')+v.required+tr(' 件空间。更改概率后按新值编译。',' items. The compiler recalculates the buffer when you change the probability.'),'note'))
  }
  if(s.space_preference){
    const pref=node('label',tr('建设偏好','Construction preference')),menu=node('select')
    menu.id='space_preference'
    options(menu,[['resources',tr('节省资源','Save materials')],['balanced',tr('均衡','Balanced')],['compact',tr('节省空间','Save space')],['custom',tr('自定义地价','Custom land price')]],s.space_preference)
    pref.append(menu)
    const price=numeric(tr('每格等效工时（秒）','Machine-seconds per tile'),0,'','tile_work')
    const recovery=numeric(tr('在途物资回收率（%）','In-transit stock recovered (%)'),0,100,'inventory_recovery')
    recovery.lastChild.step=price.lastChild.step='any'
    price.lastChild.value=s.tile_work??0
    recovery.lastChild.value=+((s.inventory_recovery??1)*100).toPrecision(12)
    menu.onchange=()=>{price.hidden=price.lastChild.disabled=menu.value!=='custom'}
    menu.onchange()
    risk.append(pref,price,recovery)
  }
  if(s.production_horizon!==undefined){
    const row=numeric(tr('预计每次连续生产时长（秒）','Expected time per run (seconds)'),1,2147483647,'production_horizon')
    row.lastChild.value=s.production_horizon
    risk.append(row)
  }
  if(s.risk_horizon!==undefined){
    const row=numeric(tr('持续生产库存评估时长（秒）','Inventory assessment (seconds)'),1,86400,'risk_horizon')
    row.lastChild.value=s.risk_horizon
    risk.append(row)
  }
  const charges=plan.startup||[]
  $('startup').hidden=!charges.length
  $('charges').replaceChildren(...charges.map(v=>node('p',label(v.material)+(v.kind==='item'?
    (v.shared?' · '+v.machines+tr(' 台机器共用回收带，每段带头放 ',' machines share a return belt. Add ')+v.count+tr(' 件。箱数和位置见编译报告。',' items at each belt start. The result shows chest counts and positions.'):
    ' · '+count(v.machines,' 个箱','chest')+tr('，每箱 ',' × ')+count(v.count,' 件','item')+tr('，共 ',', total ')+count(v.machines*v.count,' 件','item')+tr('。','.')):
    ' · '+fmt(v.temperature)+tr(' °C，回路在制量 ',' °C, loop work in progress: ')+fmt(v.working)+tr('，另留 ',', plus a reserve of ')+fmt(v.margin)+tr('。请持续供液到自动停泵。标记是罐内读数，实际投料还包括管网与机器存量。','. Supply fluid until the pump stops. The marker counts only the tank. Actual input also fills pipes and machines.'))+startupReason(v),'note')))
  for(const g of plan.liquid_guards||[])$('charges').append(node('p',label(g.fluid)+tr(' 回流优先，罐存高于 ',' · Returns first. Above a tank level of ')+fmt(g.minimum)+tr(' 后才开启回路外的 ',', enable ')+g.consumers.length+tr(' 道工序。',' steps outside the loop.'),'note'))
  $('boxChoice').hidden=!charges.some(v=>v.kind==='item')
  $('startup_mode').value=s.startup_mode||'manual'
  $('edges').replaceChildren()
  for(const [item,n] of Object.entries(plan.supplies)){
    const row=node('div','','inlet')
    const direction=node('label',label(item)+tr(' · 计划 ',' · Plan ')+fmt(n.supply)+'/s')
    row.title=item
    const select=node('select');select.dataset.item=item
    select.add(new Option(tr('自动安排','Automatic'),''))
    for(const [side,name] of Object.entries(edgeMode))select.add(new Option(name,side))
    if(n.kind==='item'){
      const g=node('optgroup');g.label=tr('贯通带 · 可重复拼接','Through belt · repeatable')
      for(const k of keys(edgeMode))g.append(new Option(sides[k]+tr('进',' to ')+sides[opposite[k]]+tr('出 · 贯通',' · through'),k+'+'))
      select.append(g)
    }
    const r=s.input_rules?.[item]
    if(r)select.value=r.edge+(r.through?'+':'')
    direction.append(select)
    const caption=node('label',tr('上限 / 秒','Limit / s')),limit=node('input')
    limit.type='number';limit.min='0';limit.step='any';limit.placeholder=tr('不限','Unlimited')
    limit.dataset.item=item;limit.value=s.input_limits?.[item]??''
    limit.setAttribute('aria-label',label(item)+tr('每秒进料上限','Input limit per second'))
    caption.append(limit);row.append(direction,caption);$('edges').append(row)
    if(plan.perishable?.[item]){
      const field=numeric(label(item)+tr(' · 入口新鲜度（%）',' · Inlet freshness (%)'),0,100,'fresh-'+item)
      const el=field.lastChild
      el.required=false;el.step='any';el.dataset.fresh=item;el.placeholder=tr('留空比较不同新鲜度','Blank to compare freshness')
      if(s.freshness?.[item])el.value=100*s.freshness[item]
      $('edges').append(field)
    }
  }
  $('qualityPanel').hidden=!plan.quality_groups&&!plan.quality_sorting
  $('qualityPanel').open=!!s.material_qualities||!!s.sort_qualities
  $('gradeRows').replaceChildren()
  if(plan.quality_sorting){
    const row=node('label',tr('按品质分开交付（传送带）','Separate outputs by quality (belts)')),toggle=node('input')
    toggle.type='checkbox';toggle.id='sortQualities';toggle.checked=!!s.sort_qualities
    row.append(toggle);$('gradeRows').append(row)
  }
  for(const [key,g] of Object.entries(plan.quality_groups||{})){
    const names=g.items.map(label).join(' · ')
    const row=node('label',names),picker=node('select')
    picker.dataset.materialGrade=key;picker.disabled=g.locked
    options(picker,g.choices.map(q=>[q,label(q)]),g.selected)
    row.title=names;row.append(picker);$('gradeRows').append(row)
  }
  $('stackPanel').hidden=!plan.stacks
  $('stackPanel').open=!!s.stack_multipliers||!!s.belt_stacks
  $('layerNote').hidden=!(plan.belt_stack_limit>1)
  $('stackRows').replaceChildren()
  for(const [item,info] of Object.entries(plan.stacks||{})){
    const field=numeric(label(item)+tr(' · 基数 ',' · Base ')+info.base+tr(' × 倍数',' × multiplier'),0,info.measured/info.base,'stack-'+item)
    const input=field.lastChild
    input.dataset.stack=item;input.required=false;input.step='any'
    input.placeholder=tr('自动 · 每格 ','Auto · per slot ')+info.measured
    input.oninput=()=>{
      const size=input.valueAsNumber*info.base
      const invalid=input.validity.badInput||(input.value!==''&&!(size>=1&&size<=info.measured+1e-8&&Math.abs(size-Math.round(size))<=1e-8))
      input.setCustomValidity(invalid?label(item)+tr(' 每格数量须为正整数，游戏实测上限为 ',' needs a whole number of items per slot. The game limit is ')+info.measured:'')
    }
    input.value=s.stack_multipliers?.[item]??''
    $('stackRows').append(field)
    if(plan.belt_stack_limit>1){
      const row=numeric(label(item)+tr(' · 带上层数，上限 ',' · Belt layers, max ')+plan.belt_stack_limit,1,plan.belt_stack_limit,'layers-'+item)
      const layers=row.lastChild
      layers.dataset.layers=item;layers.required=false;layers.step=1;layers.placeholder='1'
      layers.value=s.belt_stacks?.[item]??''
      $('stackRows').append(row)
    }
  }
  $('reserve').checked=!!s.reserves?.length
  $('reservePanel').hidden=!keys(plan.consumers).length
  $('reserveRows').replaceChildren()
  for(const [item,steps] of Object.entries(plan.consumers)){
    const group=node('section');group.dataset.item=item
    const rule=s.reserves?.find(r=>r.fluid===item)
    const min=numeric(label(item)+tr(' · 保留量',' · Reserve'),1,2147483647,'minimum-'+item)
    min.lastChild.value=rule?.minimum??''
    group.append(min)
    for(const step of steps)group.append(checked(step.ordinal+' · '+label(step.recipe)+' × '+step.count,step.id,'consumer',!!rule?.consumers.includes(step.id)))
    $('reserveRows').append(group)
  }
}
function describe(v){
  if(v.kind==='belt')return fmt(v.speed)+tr('/s · 地下跨度 ','/s · Span ')+v.span+(v.splitter?tr(' · 可分流',' · Can split'):'')
  if(v.kind==='arm'){
    const reach=$('adjustable').checked&&v.adjustment?tr('可达 ','Reach ')+v.adjustment:tr('固定 ','Fixed ')+count(v.reach,' 格','tile')
    return reach+tr(' · 抓取 ',' · Hand ')+v.hand+' · '+fmt(v.rotation*21600)+tr('°/秒 · ','°/s · ')+fmt(v.watts/1000)+' kW'+(v.full?tr(' · 满手再转运',' · Waits for a full hand'):'')+(v.belt_stack>1?tr(' · 带上层数 ',' · Belt layers ')+v.belt_stack:'')
  }
  if(v.kind==='pole')return tr('覆盖半径 ','Supply radius ')+v.radius+tr(' · 线长 ',' · Wire reach ')+v.wire+' · '+count(v.connections,' 个接头','connection')
  if(v.kind==='startup-pump')return fmt(v.per_tick*60)+'/s · '+fmt(v.watts/1000)+' kW'
  if(v.kind==='tank')return tr('容量 ','Capacity ')+v.volume+' · '+v.ports.length+tr(' 个管口',' ports')
  return v.span?tr('地下跨度 ','Underground span ')+v.span:v.slots?v.size.join(' × ')+' · '+count(v.slots,' 个槽位','slot'):v.size.join(' × ')+tr(' 格',' tiles')
}
function showDevices(plan,s){
  $('armOption').hidden=s.adjustable===undefined
  $('adjustable').checked=!!s.adjustable
  const arms=[]
  $('adjustable').onchange=()=>arms.forEach(update=>update())
  $('deviceRows').replaceChildren()
  $('catalog').textContent=(state.source.hardware?tr('游戏实测目录','Measured in game'):tr('内置原型目录','Built-in catalog'))+' · '+plan.base+' · '+label(s.planet)
  for(const [key,title] of Object.entries(categories)){
    const section=node('section');section.dataset.group=key
    section.append(node('h3',title))
    const choices=plan.options[key],selected=s.allowed_devices[key]||plan.defaults[key]
    if(!choices.length)section.append(node('p',tr('本次采集未找到可用原型。','No suitable prototypes found in this snapshot.'),'note'))
    for(const device of choices){
      const name=device.quality?label(device.prototype)+' · '+label(device.quality):label(device.name)
      const row=checked(name,device.name,key,selected.includes(device.name),multiple.has(key)?'checkbox':'radio')
      row.title=[device.name,device.tunnel,device.splitter].filter(Boolean).join(' / ')
      const detail=node('small',describe(device))
      if(device.kind==='arm'){
        const update=()=>{
          detail.textContent=describe(device)
          const offset=$('adjustable').checked&&device.adjustment?(device.vectors.offset?tr(' · 可调落点',' · Adjustable drop'):tr(' · 默认落点',' · Default drop')):''
          row.title=device.name+tr('\n默认臂长 ','\nDefault reach ')+count(device.reach,' 格','tile')+tr(' · 伸缩 ',' · Extension ')+fmt(device.extension*60)+tr(' 格/秒',' tiles/s')+offset+tr('\n旋转和伸缩同时进行，实际搬运量还取决于供料、带速和抓取量。','\nRotation and extension happen together. Actual throughput also depends on supply, belt speed and hand size.')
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
  $('planetOption').hidden=!(p.eligible_planets?.length>1)
  options($('planet'),(p.eligible_planets??[p.planet]).map(k=>[k,label(k)]),s.planet)
  const initial={options:p.options,defaults:p.defaults,rejected:p.rejected},chosen={}
  $('deviceRows').onchange=event=>{
    const group=event.target.closest('[data-group]')
    if(group)chosen[group.dataset.group]=Array.from(group.querySelectorAll('input:checked'),box=>box.value)
  }
  $('planet').onchange=()=>{
    const planet=$('planet').value
    const profile=p.device_profiles?.find(v=>v.worlds.includes(planet))??initial
    p.options=profile.options;p.defaults=profile.defaults;p.rejected=profile.rejected
    const allowed_devices={...(profile===initial?s.allowed_devices:{}),...chosen}
    showDevices(p,{planet,allowed_devices,adjustable:s.adjustable===undefined?undefined:$('adjustable').checked})
    refresh()
  }
  $('beaconOption').hidden=s.optimize_beacons===undefined
  $('optimizeBeacons').checked=!!s.optimize_beacons
  $('surplusBlock').hidden=!Object.keys(p.surplus||{}).length
  $('retentionBlock').hidden=!keys(p.outlet_rules).length
  $('retentionRows').replaceChildren()
  for(const k of keys(p.outlet_rules)){
    const row=numeric(label(k),1,1000000000,'reserve-out-'+k),input=row.lastChild
    input.dataset.material=k
    input.value=s.outlet_reserves?.[k]??''
    const rule=p.outlet_rules[k]
    input.placeholder=rule.automatic>0?tr('自动 ','Auto ')+fmt(rule.automatic):tr('默认不保留','No default reserve')
    if(rule.kind==='fluid')input.oninput=refresh
    input.required=false
    $('retentionRows').append(row)
  }
  const speeds=[...new Set(p.options.belts.map(v=>v.speed))]
  if(s.input_speed>0&&!speeds.includes(s.input_speed))speeds.push(s.input_speed)
  options($('input_speed'),[[0,tr('由允许的设备决定','Use allowed belts')],...speeds.map(v=>[v,fmt(v)+tr(' / 秒',' / s')])],s.input_speed??0)
  for(const k of ['limit','delivery','surplus_output','regulation','signals','input_layout'])$(k).value=s[k]??''
  for(const k of keys(bounds))$(k).value=s.optimization[k]
  $('searchMode').value=s.optimization.mode
  $('intensity').value=s.optimization.intensity
  for(const k of ['auto_workers','auto_limit'])$(k).checked=s.optimization[k]
  $('max_area').value=s.optimization.max_area??''
  $('feedback').checked=s.optimization.feedback
  setShape(s.optimization.shape)
  const choices=state.cap.guides.map(k=>[k,guideName[k]])
  if(!state.cap.guides.includes(s.optimization.guide))choices.push([s.optimization.guide,guideName[s.optimization.guide]+tr('（本机不可用）',' (unavailable)')])
  options($('guide'),choices,s.optimization.guide)
  options($('accept'),state.cap.accepts.filter(k=>k==='static'||!p.objectives&&k===(p.startup?'cold':'warm')).map(k=>[k,modeName[k]]),'static')
  $('runtime').textContent='C++ '+state.cap.version+' · '+state.cap.guides.map(k=>guideName[k]).slice(1).join(tr('、',', '))+
    (state.cap.accepts.includes('warm')?tr('。已连接独立 FactoryBench 环境。','. Isolated FactoryBench connected.'):tr('。本机已启用原生静态复核。','. Native static verification enabled.'))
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
  $('autoHint').textContent=automatic?tr('首轮直接参与评选。规划含 ','The first round counts. This plan has ')+count(g.freedom.groupable_rows,' 道可分组工序','groupable step')+tr('、',', ')+count(g.constraints.return_materials,' 种回流物料','recirculated material')+tr('，每道工序最多 ',' and up to ')+count(g.constraints.max_inputs,' 种输入','input')+tr('。实际分配见验收报告。',' per step. See the report for actual settings.'):tr('按指定的起点数、轮次和内循环上限试排。','Try layouts using the specified starts, rounds and inner limit.')
  const chest=$('delivery').value==='chest'
  if($('sortQualities'))$('sortQualities').disabled=chest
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
  const meterFluid=state.plan.startup?.some(v=>v.kind==='fluid')||
    Object.entries(state.plan.outlet_rules||{}).some(([key,v])=>v.kind==='fluid'&&(v.automatic>0||$('reserve-out-'+key).value))
  for(const el of $('deviceRows').children){
    const k=el.dataset.group
    el.hidden=k==='buffers'?!state.plan.options.buffers.length:
      k==='pumps'?!meterFluid&&!(state.plan.boundary_fluids&&state.plan.options.pumps.length):
      k==='chests'?!chest:k==='tanks'?!meterFluid&&!guard&&!state.plan.liquid_guards:
      ['pipes','buried_pipes'].includes(k)?!state.plan.fluids:false
  }
  $('gap').textContent=$('input_layout').value==='mixed'?tr('允许两种原料从同一条带进入。按传送方向区分左右，入口标识依次列出左、右原料。','Two materials may share an inlet. Facing the direction of travel, supply the first signal on the left and the second on the right.'):$('input_layout').value==='centralized'?tr('同料入口并排，同种物品按入口均分需求。同侧不同原料组之间至少留两格。','Group inlets by material and split demand evenly. Leave at least two tiles between different groups on the same edge.'):tr('同种原料可分散到多个入口，靠近各自机列。','Several inlets can supply the same material near each row.')
  const rules=[...$('edges').querySelectorAll('select')].filter(c=>c.value)
  const axis=c=>['top','bottom'].includes(c.value.replace('+',''))
  const pass=rules.filter(c=>c.value.endsWith('+'))
  $('edgeHint').textContent=pass.length===0?tr('可以单独选边。贯通带在对侧接续下一座工厂。','Choose a side for each input. Through belts continue into the next factory on the opposite side.'):
    pass.some(c=>axis(c)!==axis(pass[0]))?tr('贯通带需要沿同一方向拼接。','All through belts must share one tiling axis.'):
    rules.some(c=>!pass.includes(c)&&axis(c)===axis(pass[0]))?tr('其他原料不能占用接缝，请选自动或另外两侧。','Other inputs cannot use a joining edge. Choose Auto or another side.'):
    (axis(pass[0])?tr('上下拼接，其他原料默认从左侧进。','Vertical tiling. Other materials enter from the left by default. '):tr('左右拼接，其他原料默认从上侧进。','Horizontal tiling. Other materials enter from the top by default. '))+tr('成图后显示理论座数。','The result shows the theoretical copy count.')
}
function settings(){
  const f={optimization:{guide:$('guide').value,shape:$('ratio').dataset.shape,feedback:$('feedback').checked},
    limit:+$('limit').value,fixed_machines:$('fixed').value==='fixed',allowed_devices:{},
    delivery:$('delivery').value,regulation:$('regulation').value,signals:$('signals').value,input_layout:$('input_layout').value,input_speed:+$('input_speed').value}
  if(!$('startup').hidden)f.startup_mode=$('startup_mode').value
  f.planet=$('planet').value
  if($('reliability')){
    const p=$('reliability').valueAsNumber
    if(!(p>0&&p<100)){openTab('inputs');throw Error(tr('冷启动成功概率须大于 0 且小于 100%。','Cold start success must be greater than 0 and less than 100%.'))}
    f.reliability=p/100
  }
  if($('space_preference')){
    f.space_preference=$('space_preference').value
    f.inventory_recovery=$('inventory_recovery').valueAsNumber/100
    if(f.space_preference==='custom')f.tile_work=$('tile_work').valueAsNumber
    else delete f.tile_work
  }
  if($('production_horizon'))f.production_horizon=$('production_horizon').valueAsNumber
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
    if(!selected.size){openTab('hardware');throw Error(tr('请至少选择一种','Choose at least one option for ')+categories[key])}
  }
  const rules=[]
  for(const el of $('edges').querySelectorAll('select'))if(el.value){
    const edge=el.value.replace('+','')
    rules.push([el.dataset.item,el.value.endsWith('+')?{edge,through:true}:{edge}])
  }
  if(rules.length)f.input_rules=Object.fromEntries(rules)
  const limits=[]
  for(const el of $('edges').querySelectorAll('input[data-item]'))if(el.value!==''){
    if(!(el.valueAsNumber>0)){openTab('inputs');el.focus();throw Error(tr('供料上限需大于零，留空表示不限。','Input limits must be positive. Leave blank for unlimited supply.'))}
    limits.push([el.dataset.item,el.valueAsNumber])
  }
  if(limits.length||state.plan.settings.input_limits)f.input_limits=Object.fromEntries(limits)
  const fresh=[]
  for(const el of $('edges').querySelectorAll('input[data-fresh]'))if(el.value!==''){
    if(!(el.valueAsNumber>0&&el.valueAsNumber<=100)){openTab('inputs');el.focus();throw Error(tr('入口新鲜度应大于 0 且不超过 100%。','Inlet freshness must be greater than 0 and at most 100%.'))}
    fresh.push([el.dataset.fresh,el.valueAsNumber/100])
  }
  if(fresh.length)f.freshness=Object.fromEntries(fresh)
  const materialGrades=[]
  for(const el of $('gradeRows').querySelectorAll('select'))if(!el.disabled&&el.value!=='normal')materialGrades.push([el.dataset.materialGrade,el.value])
  if(materialGrades.length)f.material_qualities=Object.fromEntries(materialGrades)
  if(f.delivery==='belt'&&$('sortQualities')?.checked)f.sort_qualities=true
  const layers=[]
  for(const el of $('stackRows').querySelectorAll('[data-layers]'))if(el.value!==''||el.validity.badInput){
    const n=el.valueAsNumber,max=state.plan.belt_stack_limit
    if(!(Number.isInteger(n)&&n>=1&&n<=max)){
      openTab('inputs');$('stackPanel').open=true;el.focus()
      throw Error(label(el.dataset.layers)+tr(' 的带上层数须为整数，范围 1–',' requires whole belt layers in the range 1–')+max)
    }
    if(n>1)layers.push([el.dataset.layers,n])
  }
  if(layers.length)f.belt_stacks=Object.fromEntries(layers)
  const stacks=[]
  for(const el of $('stackRows').querySelectorAll('[data-stack]'))if(el.value!==''||el.validity.badInput){
    const key=el.dataset.stack,{base,measured}=state.plan.stacks[key],size=el.valueAsNumber*base
    if(!(size>=1&&size<=measured+1e-8&&Math.abs(size-Math.round(size))<=1e-8)){
      openTab('inputs');$('stackPanel').open=true;el.focus()
      throw Error(label(key)+tr(' 每格数量须为正整数，游戏上限为 ',' requires a whole number of items per slot, up to ')+measured)
    }
    stacks.push([key,el.valueAsNumber])
  }
  if(stacks.length)f.stack_multipliers=Object.fromEntries(stacks)
  if($('reserve').checked){
    f.reserves=[]
    for(const row of $('reserveRows').children){
      const consumers=Array.from(row.querySelectorAll('input[type=checkbox]:checked'),box=>box.value)
      if(consumers.length)f.reserves.push({fluid:row.dataset.item,minimum:+row.querySelector('input[type=number]').value,consumers})
    }
    if(!f.reserves.length){openTab('inputs');throw Error(tr('请至少选择一道可消耗余量的工序。','Select at least one step that can consume the surplus.'))}
  }
  return f
}
function productName(p){
  const name=p.name.replace(/\[(?:img=|item=|fluid=|recipe=)[^\]]+\]/g,'').trim()
  if(name&&name!=='Planner snapshot')return name
  const names=keys(p.targets).filter(k=>p.targets[k]>(p.surplus?.[k]||0)).map(label)
  names.push(...keys(p.objectives||{}).map(label))
  if(!names.length)return tr("生产线",'Production line')
  return names.slice(0,2).join(tr('、',', '))+(names.length>2?tr(' 等',' and others'):'')+tr('生产线',' production line')
}
function totals(items){
  return Object.entries(items).map(([name,v])=>label(name)+' '+rate(v,name)).join(tr('、',', '))
}
function figures(){
  const p=state.plan,r=state.result?.summary
  const g=p.graph
  const metrics=r?[
    [tr('生产设备','Machines'),r.machines+tr(' 台','')],
    [tr('主体尺寸','Main size'),r.body_span.join(' × ')],
    [tr('主体面积','Main area'),fmt(r.body_area)+tr(' 格',' tiles')],
    [tr('完整蓝图 · ','Full · ')+fmt(r.area)+tr(' 格',' tiles'),r.width+' × '+r.height],
    [tr('建造工时','Construction work')+(r.construction.unpriced.length?tr(' · 已估',' · est.'):''),labor(r.construction)]
  ]:[
    [tr('计划设备','Planned machines'),g.machines+tr(' 台','')],
    [tr('生产工序','Production steps'),g.steps+tr(' 组','')],
    [tr('外供原料','External inputs'),keys(p.supplies).length+tr(' 种','')],
    [tr('对外输出','Outputs'),totals({...p.targets,...p.objectives})]
  ]
  $('figures').replaceChildren(...metrics.map(([name,value])=>{
    const el=node('div');el.append(node('small',name),node('strong',value));el.title=value;return el
  }))
  const badge=$('badge')
  badge.className=r?(state.edited||!deliverable()?'dirty':'ok'):''
  badge.textContent=r?(state.result.rechecking?tr('复核未完成','Check incomplete'):state.edited?tr('设置已更改','Settings changed'):modeName[state.result.assessment.mode]+(state.result.assessment.passed?tr('通过',' passed'):tr('未通过',' failed'))):
      state.example?tr('Planner 示例','Planner example'):tr('计划已导入','Plan imported')
}
function showSummary(){
  const result=state.result,p=state.plan
  const el=$('summary');el.replaceChildren()
  if(!p){el.textContent=tr('支持 Factory Planner 快照和 FactoryCC 生产 IR。','Supports Factory Planner snapshots and FactoryCC production IR.');return}
  if(!result){
    const g=p.graph
    const graph=node('b',[
      count(g.nets,' 种物料','material'),count(g.edges,' 条工序依赖','dependency','dependencies'),
      count(g.machine_ports,' 个机器端口','machine port')
    ].join(' · '))
    graph.title=tr('每对有供需关系的工序按方向计一次。端口按计划台数展开，含燃料。','Each directed pair of supplying and consuming steps counts once. Ports include fuel for each planned machine.')
    el.append(graph,tr('机器占地 ','Machines occupy ')+g.machine_area+tr(' 格，未计物流和供电。计划上限 ',' tiles before transport and power. Planned limit: ')+count(g.machine_limit,' 台','machine')+tr('。','.'))
    return
  }
  const r=result.summary,feeds=r.ports.filter(v=>v.continuation),profile=state.view.profile
  if(result.rechecking)el.append(node('b',tr('上次报告为','Last report: ')+modeName[result.assessment.mode]+tr('，请重新复核通过后取图。','. Verify again before taking the blueprint.')))
  if(state.edited)el.append(node('b',tr('当前图仍对应上次编译','Showing the last compiled layout')))
  if(!profile)el.append(node('b',tr('已重放保存的设计 · 点击编译将从生产计划重新搜索','Saved design replayed · Compile to search again from the production plan')))
  if(r.startup?.length)el.append(node('b',tr('可在物料菜单中定位启动投料','Find startup charges in the material menu')))
  if(feeds.length){
    const first=feeds[0],vertical=first.edge==='top'||first.edge==='bottom'
    const n=Math.min(...feeds.map(x=>x.continuation.copies))
    el.append(node('b',(vertical?tr('竖直每 ','Tile vertically every ')+r.height:tr('水平每 ','Tile horizontally every ')+r.width)+tr(' 格拼接 · 理论共供 ',' tiles · Supports up to ')+n+tr(' 座（含本座）',' copies (including this one)')),
      feeds.map(v=>label(v.item)+' '+sides[v.edge]+tr('进',' to ')+sides[v.continuation.edge]+tr('出 · 满带 ',' · Full belt ')+fmt(v.continuation.capacity)+tr('/s · 本座 ','/s · Local ')+fmt(v.required_rate)+tr('/s · 剩余 ','/s · Remaining ')+fmt(v.continuation.remaining)+'/s').join('　'))
  }else{
    const control=r.reserves.map(v=>label(v.fluid)+tr(' 保留 ',' reserve ')+fmt(v.minimum)).join(tr('、',', '))
    const inlets=r.ports.filter(v=>v.role==='input').length
    el.append(node('b',count(inlets,' 个入口','inlet')+' · '+count(r.branches,' 处分流','split')),
      (control?control+'　':'')+totals({...r.targets,...Object.fromEntries(Object.entries(r.services||{}).map(([k,v])=>[k,v.planned]))})+(profile?'　·　'+count(profile.unique_layouts,' 个不同可行布局','distinct feasible layout')+tr('　·　编译 ',' · Compile ')+fmt(profile.total_ms)+' ms':''))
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
  if(view.result_id!==r.result_id||view.design.verification.result.sig!==r.summary.sig)throw Error(tr('布局与当前结果不符','Layout differs from the current result'))
  return view
}
function showMaterials(view){
  const materials=[...new Set(view.layout.paths.map(v=>v.key))].sort()
  const labels=[['',tr('全部物料','All materials')]]
  if(view.layout.startup.length)labels.push(['@startup',tr('定位启动投料','Find startup charges')])
  options($('highlight'),labels.concat(materials.map(k=>[k,label(k)])),'')
  $('power').checked=false
}
async function importPlan(text,example=false){
  state.attempt={op:'prepare'}
  let source
  try{source=JSON.parse(text)}catch{throw Error(tr('计划文件不是有效的 JSON，请核对文件内容。','Invalid JSON. Check the plan file.'))}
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
  const title=node('b',tr('计算中 · ','Computing · ')+(r.elapsed_ms/1000).toFixed(1)+tr(' 秒',' s'),'computing')
  const summary=$('summary')
  summary.replaceChildren(title,r.stage)
  if(g){
    const detail=node('span',tr(' · 已试排 ',' · Tried ')+g.attempts+tr(' 次 · 搜索完成 ',' layouts · Completed ')+g.completed+'/'+g.batches+tr(' 批',' batches'))
    detail.title=tr('每种设备组合在所属起点每轮搜索算一批。同一起点的多种组合共用本轮上限。成对排布另计，搜索后还要复核蓝图。','Each equipment combination counts as one batch per start per round. Combinations share the round limit for that start. Paired layouts count separately. Verification follows the search.')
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
  $('summary').textContent=tr('正在提交…','Submitting…')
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
    if(r.job_id!==state.job)throw Error(tr('结果与当前任务不匹配','Result does not match the current job'))
    if(r.state==='rejected'||r.state==='exhausted'){
      showError({diagnostic:r.diagnostic});showSummary()
      return
    }
    if(r.state==='done')break
    if(r.state!=='running')throw Object.assign(Error(r.error),{diagnostic:r.diagnostic})
    showProgress(r)
    await new Promise(resolve=>setTimeout(resolve,performance.now()-started<1000?80:350))
  }
  if(r.summary.sig!==r.assessment.attempts.at(-1).sig||r.assessment.mode!==task.accept||(r.assessment.passed&&r.assessment.accepted!==r.summary.sig))throw Error(tr('复核记录与蓝图不一致','Verification record does not match the blueprint'))
  if(verify){
    if(r.result_id!==old.result_id||r.summary.sig!==old.summary.sig)throw Error(tr('复核对象与原方案不一致','Verification target differs from the original design'))
  }else{
    $('summary').textContent=tr('正在读取蓝图 · ','Reading blueprint · ')+r.summary.entities+tr(' 个实体',' entities')
    const view=await resultView(r)
    Object.assign(state,{view,edited:false})
    showMaterials(view)
  }
  state.result=r
  if(!r.assessment.passed)showError({diagnostic:r.diagnostic,message:tr('验收未通过','Acceptance failed')},r.assessment)
  figures();showSummary()
  if(!verify)setView('physical')
  if(r.history_error)message(tr('已生成蓝图，无法写入历史记录。','Blueprint ready. Could not save history. ')+r.history_error,true)
  if(verify||!r.assessment.passed)report()
}
function dialog(title,...items){
  $('dialogTitle').textContent=title
  $('details').replaceChildren(...items)
  $('dialog').showModal()
}
function inletPlans(d){
  if(!d?.inlet_plans?.length)return
  const section=node('details')
  section.append(node('summary',tr('集中进料试排','Grouped inlet trials')+' · '+d.inlet_plans.length),
    node('p',tr('每种原料显示入口数、每口流量和满足该流量的最低带速。通过数只计静态复核。','Each material shows the inlet count, rate per inlet and slowest belt with enough capacity. Pass counts cover static checks only.'),'note'))
  section.append(table([tr('入口方案','Inlet plan'),tr('通过 / 试排','Passed / tried'),tr('方案受阻原因','Layout conflicts')],
    d.inlet_plans.map(v=>[
      v.inputs.map(x=>label(x.material)+' '+x.count+' × '+fmt(x.per_port)+'/s ('+label(x.minimum_belt)+')').join(' · '),
      v.passed+' / '+v.attempts,Object.entries(v.failures).map(([k,n])=>k+' × '+n).join(' · ')||'—'])))
  return section
}
function table(heads,rows){
  const t=node('table')
  for(const [i,row] of [heads,...rows].entries()){
    const line=node('tr')
    for(const val of row)line.append(node(i?'td':'th',String(val)))
    t.append(line)
  }
  return t
}
const labor=(c,variable=false)=>!c.captured||!Object.keys(c.raw).length?tr('未估价','Unpriced'):
  fmt((variable?c.variable_us:c.total_us)/1e6)+tr(' 秒',' s')
const reasons={no_catalog:tr('快照缺少建造配方','Snapshot lacks construction recipes'),no_placement:tr('缺少放置物品','Missing placeable item'),quality:tr('品质未估价','Quality not priced'),no_supply:tr('未找到可用配方或采集路径','No available recipe or gathering route')}
function constructionReport(r,nodes){
  const c=r.construction,b=r.selection,p=r.rated_power
  const modes={none:tr('无信号','None'),minimal:tr('最少信号','Minimal'),auto:tr('自动','Auto'),strong:tr('强控制','Strict')}
  nodes.push(node('p',tr('信号网络 · ','Circuits · ')+modes[r.signals.mode]+tr(' · 红绿线 ',' · Red/green wires ')+r.signals.links+tr(' 条','')))
  const feedback=r.signals.feedback
  const audit=r.signals.audit,t=r.topology
  if(audit?.rated_direct_sources)nodes.push(node('p',audit.rated_direct_sources+
    tr(' 处直插共用出料库存，仅校验额定流量。要控制缺料分配，请选强控制。',' shared direct outputs checked at rated flow only. Use Strict for shortage control.'),'note'))
  if(audit?.quota_targets)nodes.push(node('p',tr('末端限产 · 装机产能限制 ','Output limits · Capped by capacity ')+audit.capacity_limited+
    tr(' 台 · 完工脉冲限制 ',' machines · By completion pulses ')+(audit.quota_targets-audit.capacity_limited)+tr(' 台',' machines')))
  if(t?.holding_items!=null)nodes.push(node('p',tr('物流估算 · 在途 ','Transport estimate · In transit ')+fmt(t.moving_items)+
    tr(' 件 · 分支到料时间差折合 ',' items · Branch delay equivalent ')+fmt(t.alignment_items)+tr(' 件',' items'),'note'))
  if(t?.outage_fraction!=null)nodes.push(node('p',tr('单个供料点停供，按剩余供给等比缩减需求后，线路导致的最大额外缺口约占该物料计划需求的 ',
    'With one source offline and demand scaled to remaining supply, routing alone can leave an estimated ')+
    fmt(t.outage_fraction*100)+tr('%。','% of planned material demand unmet in the worst case.'),'note'))
  if(t?.unprimed_fraction>0)nodes.push(node('p',tr('优先出口持续畅通时，最多有 ',
    'While priority outputs accept every item, up to ')+fmt(t.unprimed_fraction*100)+
    tr('% 的物料需求需等待优先支路积料。','% of demand for a material depends on the priority branch backing up.'),'note'))
  const probe=feedback?.shortage
  if(probe)nodes.push(node('p',tr('缺料检查 · 供料带 ','Shortage check · Feeds ')+probe.feeds+
    tr(' · 每条单件到料次数 ',' · Isolated item pulses per feed ')+probe.arrivals+tr(' · 超出偏差范围 ',' · Outside tolerance ')+probe.outside_envelope+
    tr(' · 未取走 ',' · Unclaimed ')+probe.unclaimed+tr(' 件 · 最长到达时间 ',' items · Longest travel ')+probe.longest_transit_ticks+' ticks'))
  if(feedback?.components)nodes.push(node('p',tr('局部反馈检查 · ','Local feedback · ')+feedback.components+
    tr(' 组回路 · 最长 ',' loops · up to ')+feedback.max_ticks+tr(' tick · 响应符合预期 ',' ticks · expected responses ')+
    feedback.observed+tr(' · 未判定 ',' · inconclusive ')+feedback.inconclusive+tr(' · 异常 ',' · unexpected ')+feedback.violations))
  nodes.push(node('h3',tr('综合推荐','Recommended')),
    node('p',tr('主体 ','Main area ')+fmt(r.body_area)+tr(' 格 · 布局用料 ',' tiles · Layout materials ')+labor(c,true)+tr(' · 全厂已估 ',' · Factory estimate ')+labor(c)))
  if(b?.economics){
    const e=b.economics
    nodes.push(node('p',(b.effective_seconds!=null?tr('动态评估','Dynamic estimate'):tr('静态估算','Static estimate'))+tr(' · 有效生产 ',' · Effective production ')+fmt(b.effective_seconds??b.estimated_effective_seconds)+' / '+fmt(e.horizon)+tr(' 秒',' s')))
    nodes.push(node('p',tr('每格工时 ','Work per tile ')+fmt(e.site.seconds_per_tile)+tr(' 秒 · 实体占地 ',' s · Occupied ')+e.site.occupied_tiles+tr(' 格 · 最大临边空地 ',' tiles · Largest open edge rectangle ')+e.site.edge_tiles+tr(' 格',' tiles'),'note'))
    nodes.push(node('p',tr('固体在途占用 ','In-transit solids ')+fmt(e.inventory_seconds)+tr(' 秒 · 预计回收 ',' s · Recoverable ')+fmt(e.inventory_recovered_seconds)+tr(' 秒',' s'),'note'))
    if(b.work_per_effective_second!=null)nodes.push(node('p',tr('每有效生产秒的投入 ','Work per effective second ')+fmt(b.work_per_effective_second),'note'))
    if(b.economic_scope==='known_work_only'||!e.inventory_complete)nodes.push(node('p',tr('有缺价项，仅统计已知工时。','Some prices are missing. Only known work is shown.'),'note'))
    if(b.effective_seconds==null&&!e.forecast.complete)nodes.push(node('p',tr('仅覆盖可估计的交付路径。','Only modelled delivery paths are included.'),'note'))
  }
  if(b?.cost_loss!=null)nodes.push(node('p',tr('与本次可行方案的单项最低值相比，主体面积多 ','Compared with the best individual values, main area is up ')+fmt(100*b.area_loss)+tr('%，布局用料工时多 ','% and construction work is up ')+fmt(100*b.cost_loss)+tr('%。','%.'),'note'))
  else if(b?.known_work_loss!=null)nodes.push(node('p',tr('缺价清单相同的方案中，已知制造工时比最低值多 ','Known manufacturing work above the minimum with the same unpriced bill ')+fmt(b.known_work_loss*100)+'%','note'))
  else if(b)nodes.push(node('p',c.captured?tr('该方案缺少有效工时基准。','No work benchmark for this layout.'):tr('快照缺少建造配方，无法比较工时。请从游戏重新导出。','Construction recipes missing. Export a new snapshot in the game to compare construction work estimates.'),'note'))
  if(b?.shape_loss!=null&&r.shape?.target)nodes.push(node('p',tr('外形超出首选区间的扣分为 ','Shape penalty outside the preferred range is ')+fmt(100*b.shape_loss)+tr('%，与面积和可比的用料工时一起评分。','%. The score also considers area and comparable construction work estimates.'),'note'))
  nodes.push(node('p',tr('电力设备额定合计 ','Total rated load ')+fmt(p.watts/1e6)+tr(' MW · 机器 ',' MW · Machines ')+fmt(p.machines/1e6)+tr(' MW · 插件塔 ',' MW · Beacons ')+fmt(p.beacons/1e6)+tr(' MW · 物流与控制 ',' MW · Transport and control ')+fmt(p.logistics/1e6)+' MW'),
    node('p',tr('额定负载单列，未折入工时。','Rated load is listed separately from construction work. ')+(p.unrated?tr('缺少 ','Missing power ratings for ')+count(p.unrated,' 个控制器','controller')+tr('的功率。','.'):''),'note'))
  if(c.processing_us>0)nodes.push(node('p',tr('全厂已估工时 · 采集 ','Estimated factory work · Extraction ')+fmt(c.extraction_us/1e6)+tr(' 秒 · 加工及回收 ',' s · Processing and recycling ')+fmt(c.processing_us/1e6)+tr(' 秒',' s'),'note'))
  if(c.captured)nodes.push(node('p',tr('按各星球可用配方和标准设备的采集、加工与回收工时计算，单位为设备工作秒，不计星际运输。布局用料包含插件塔、塔内插件、进出料和电网。','Work covers extraction, crafting and recycling across planets in machine-seconds, excluding interplanetary transport. Layout materials include beacons, beacon modules, transport and power. ')+
    (r.beacons?.joint?tr('联合优化还计入机器和机内插件。','Joint optimization also counts machines and their modules.'):tr('机器与机内插件仅计入全厂清单。','Machines and their modules count only toward the factory total.')),'note'))
  if(r.sizing?.changes?.length){
    const part=v=>label(v.name)+(v.quality==='normal'?'':' · '+label(v.quality))
    const us=c.sizing_saved_us
    nodes.push(node('h3',tr('同一布局的设备调整','Equipment changes on this layout')),
      table([tr('定级前','Before sizing'),tr('实际安装','Installed'),tr('实体数','Entities')],
        r.sizing.changes.map(v=>[part(v.from),part(v.to),fmt(v.count)])),
      node('p',us==null?tr('调整前后的未估价项目不同或缺少建造数据，仅列数量。','Only quantities are shown because prices are missing or unpriced items differ.'):
        (us<0?tr('增加建造工时 ','Added construction work '):tr('节省建造工时 ','Construction work saved '))+fmt(Math.abs(us)/1e6)+tr(' 秒',' s'),'note'))
  }
  if(c.unpriced.length)nodes.push(node('h3',tr('未估价 · ','Unpriced · ')+count(c.unpriced.length,' 种','type')),
    table([tr('物品','Item'),tr('品质','Quality'),tr('数量','Quantity'),tr('原因','Reason')],c.unpriced.map(v=>[label(v.name),v.quality,v.count,reasons[v.reason]])))
  for(const [title,head,rows] of [
    [tr('基础资源','Raw resources'),[tr('原料','Input'),tr('预计用量','Estimated amount')],Object.entries(c.raw).map(([k,v])=>[label(k.slice(k.indexOf('/')+1)),fmt(v)])],
    [tr('建造工时明细','Construction work'),[tr('来源','Source'),tr('设备','Equipment'),tr('工作秒','Work seconds')],c.sources.map(v=>{
      const parts=v.source.split('/')
      const source=parts[0]==='craft'?label(parts[1])+' · '+parts[2]:label(parts.slice(2).join('/'))
      return [source,label(v.device)+(v.module?' · '+label(v.module):''),fmt(v.seconds)]
    })],
    [tr('建造清单','Bill of materials'),[tr('物品','Item'),tr('品质','Quality'),tr('数量','Quantity')],c.items.map(v=>[label(v.name),v.quality,v.count])]
  ]){
    if(!rows.length)continue
    const section=node('details')
    section.append(node('summary',title+' · '+count(rows.length,' 项','entry','entries')),table(head,rows))
    nodes.push(section)
  }
}
function report(){
  const r=state.result.summary,profile=state.view.profile,assessment=state.result.assessment
  const last=assessment.attempts.at(-1),stats=last.static
  const author=state.view.design.compiler
  const nodes=[node('p',(assessment.passed?tr('通过 · ','Passed · '):tr('未通过 · ','Failed · '))+modeName[assessment.mode]+' · '+fmt(assessment.elapsed_ms)+' ms'),
    node('p',tr('编译版本 ','Compiler version ')+(author?.version||tr('未记录','Not recorded'))+tr(' · 复核版本 ',' · Verification version ')+assessment.compiler.version,'note'),
    table([tr('对外输出','Outputs'),tr('目标 / 秒','Target / s'),tr('副产物 / 秒','Byproduct / s'),tr('合计核对 / 秒','Total checked / s')],Object.entries(r.targets).map(([name,q])=>{const extra=r.surplus?.[name]||0;return [label(name),fmt(q-extra),fmt(extra),fmt(stats.outputs[name])]})),
    node('p',tr('按装机负载逐台核对配方、燃料、供需与实际供货路径。最大流量残差 ','Recipes, fuel, supply, demand and routes checked by installed machine load. Maximum flow residual ')+stats.max_residual.toExponential(2)+tr('/s。','/s.'),'note')]
  if(r.consumption)nodes.push(table([tr('原料','Input'),tr('净消耗目标 / 秒','Net intake target / s'),tr('核对 / 秒','Checked / s')],
    Object.entries(r.consumption).map(([k,q])=>[label(k),fmt(q),fmt(stats.inputs[k])])))
  if(r.input_limits)nodes.push(table([tr('原料','Input'),tr('设计用量 / 秒','Planned use / s'),tr('指定上限 / 秒','Input limit / s')],
    Object.entries(r.inputs).map(([name,q])=>[label(name),fmt(q),Object.hasOwn(r.input_limits,name)?fmt(r.input_limits[name]):tr('不限','Unlimited')])))
  if(r.emissions_per_minute)for(const [k,q] of Object.entries(r.emissions_per_minute))
    nodes.push(node('p',(k==='custom-spores'?tr('FP 孢子排放 ','FP spores '):tr('FP 污染排放 ','FP pollution '))+fmt(q)+tr(' /分钟',' /min')))
  if(r.services){
    nodes.push(table([tr('设备交付','Machine delivery'),tr('计划','Planned'),tr('实装额定','Installed rating')],Object.entries(r.services).map(([k,v])=>[label(k),rate(v.planned,k),rate(v.installed,k)])))
    const grid=r.services['custom-electric-power']
    if(r.services['custom-silo-part']||r.services['custom-silo-rocket'])nodes.push(node('p',tr('组件在井内装配，装满后须发射才能继续生产。这里显示的是装配能力。','Parts stay in the silo. Launch the rocket to resume production once full. Rates describe assembly capacity.'),'note'))
    if(grid)nodes.push(table([tr('FP 总发电','FP generation'),tr('自用','On-site load'),tr('外购','Grid import'),tr('净外送','Net export'),tr('额定余量','Rated margin')],
      [[grid.gross,grid.internal,grid.import,grid.planned,grid.rated_margin].map(q=>rate(q,'custom-electric-power'))]),
      node('p',tr('额定余量已扣除已知设备和物流负载及净外送目标。FP 未计入新增物流耗电。机械臂需要启动供电，持续净输出取决于燃料、蒸汽和负载。','Rated margin deducts known machine and logistics loads and net export. FP excludes added logistics. Inserters need startup power. Sustained net export depends on fuel, steam and load.'),'note'))
    if(grid?.minimum_shortfall>0.001)nodes.push(node('p',tr('按计划供料，长期供电至少缺少 ','At the planned feed rate, sustained operation is short by at least ')+rate(grid.minimum_shortfall,'custom-electric-power')+tr('，尚未计机械臂动作。不能保证持续达产。',' before inserter motion. Sustained delivery is unverified.'),'note'))
    if(keys(r.services).some(k=>k.startsWith('custom-research-')))nodes.push(node('p',tr('请选择相应研究周期和科技包的科技。研究点随研究进度交付，实际耗包取决于当前科技。','Select a technology with matching research time and packs. Research points accrue as research progresses. Actual pack use depends on the technology.'),'note'))
  }
  if(r.fluid_networks?.length){
    nodes.push(node('h3',tr('流体网络','Fluid networks')),table([tr('物料','Material'),tr('设备数','Machines'),tr('直接接触','Direct links'),tr('供给 / 秒','Supply / s'),tr('需求 / 秒','Demand / s')],
      r.fluid_networks.map(t=>[label(t.key),t.machines.length,t.direct,fmt(t.supply),fmt(t.demand)])))
  }
  const stackRows=Object.entries(r.stacks||{}).filter(([k,v])=>v.multiplier!=null||v.base!==v.measured||r.belt_stacks?.[k])
  if(stackRows.length)nodes.push(node('h3',tr('物品堆叠','Item stacks')),
    table([tr('物品','Item'),tr('基数','Base'),tr('倍数','Multiplier'),tr('游戏上限','Game limit'),tr('规划每格','Planned per slot'),tr('带上层数','Belt layers')],
      stackRows.map(([k,v])=>[label(k),v.base,v.multiplier??tr('自动','Auto'),v.measured,v.planned,r.belt_stacks?.[k]??1])))
  if(r.material_qualities)nodes.push(node('h3',tr('物料品质','Material quality')),table([tr('物品','Item'),tr('品质','Quality')],
    Object.entries(r.material_qualities).map(([k,q])=>[label(k),label(q)])))
  if(r.sorting){
    const s=r.sorting,b=r.simulation?.sorting
    nodes.push(node('h3',tr('混带分拣','Mixed belt sorting')),
      table([tr('机器','Machines'),tr('混合带','Mixed belts'),tr('合流','Merges'),tr('筛选分流器','Filtered splitters')],
        [[s.machines,s.trunks,s.merges,s.filters]]))
    if(s.by_quality)nodes.push(table([tr('出口','Output'),tr('品质','Quality'),tr('行','Row'),tr('列','Column'),tr('计划 / 秒','Planned / s')],
      r.ports.filter(p=>p.role==='output'&&p.quality).map(p=>[label(p.item),label(p.quality),p.row,p.column,String(Number(p.required_rate.toPrecision(5)))])))
    if(b&&r.simulation.trials)nodes.push(node('p',tr('堵塞次数 ','Blockages ')+b.blocked+tr(' · 恢复 ',' · Recovered ')+b.recovered+
      tr(' · 未恢复 ',' · Pending ')+b.pending+tr(' · 最长 ',' · Longest ')+fmt(b.longest_seconds)+' s','note'))
  }
  if(r.quality_rates){
    const names={normal:tr('普通','Normal'),uncommon:tr('精良','Uncommon'),rare:tr('稀有','Rare'),epic:tr('史诗','Epic'),legendary:tr('传说','Legendary')}
    const grades=[...new Set([...Object.keys(names),...Object.values(r.quality_rates).flatMap(Object.keys)])]
      .filter(q=>Object.values(r.quality_rates).some(row=>q in row))
    nodes.push(node('h3',tr('升品产物','Quality outputs')),
      node('p',r.sorting?.by_quality?tr('目标按各品质合计，各档分带交付。以下为每秒期望产量。','Each quality has separate output belts. Rates per second count toward one combined target.'):
        tr('目标按各品质合计。各档在同一出口混合交付，以下为每秒期望产量。','The target counts all qualities together. Each outlet mixes grades. The figures below are expected rates per second.'),'note'),
      table([tr('物品','Item'),...grades.map(q=>names[q]||q)],
        Object.entries(r.quality_rates).map(([k,row])=>[label(k),...grades.map(q=>String(Number((row[q]||0).toPrecision(5))))])))
  }
  if(r.heat){
    const h=r.heat
    nodes.push(node('h3',tr('外部供热','External heat')),
      node('p',tr('工艺 ','Process ')+fmt(h.process_watts/1e6)+tr(' MW · 实装防冻 ',' MW · Installed heating ')+fmt(h.heating_watts/1e6)+' MW (FP '+fmt(h.planned_heating_watts/1e6)+' MW)'),
      table([tr('供热口','Heat inlet'),tr('行','Row'),tr('列','Column'),tr('供热功率','Heat supply'),tr('入口温度下界','Lower temperature bound')],
        h.inlets.map(v=>[sides[v.edge],v.row,v.column,fmt(v.watts/1e6)+' MW','> '+fmt(v.minimum_temperature)+' °C'])),
      node('p',tr('各入口功率按稳态负荷估算。温度为静态下界，冷启动需要预热热管，运行时还需保留传热温差。','Inlet power estimates assume steady operation. Temperatures are lower bounds. Preheat the pipes and allow for the temperature drop under load.'),'note'))
  }
  if(r.freshness){
    nodes.push(node('h3',tr('保质期与等待','Shelf life and waiting')),node('p',tr('按已安装的输送路径、机械臂和批量估算。满带停留时间用于评估积压。停机和下游堵塞会增加损耗。','Estimates use installed routes, inserters and batch sizes. Full-belt time indicates the effect of a backlog. Stoppages and downstream congestion increase spoilage.'),'note'))
    for(const [key,t] of Object.entries(r.freshness)){
      const percent=v=>fmt(100*v)+'%'
      nodes.push(node('h4',label(key)+(t.conditional?tr(' · 未填入口按满鲜估算',' · Unspecified inlets assumed fresh'):'')))
      if(t.hatch){
        const h=t.hatch
        nodes.push(node('p',tr('过期会孵化敌对单位 ','Expiry spawns hostile ')+label(h.entity)+tr('。同堆每 ','. Each group of up to ')+h.items_per_trigger+
          tr(' 件触发一次，不足一组也会触发。起点新鲜度需高于 ',' expiring together in a stack triggers a spawn. Starting freshness must exceed ')+percent(h.minimum_start)+
          tr('。停机前切断供料、排空库存并做好防御。','. Stop supply, drain stock and secure the area before shutdown.'),'warn'))
        if(h.intakes?.length)nodes.push(table([tr('设备编号','Machine ID'),tr('进料臂编号','Intake arm ID'),tr('待用库存低于此值时补料','Refill below this stock')],h.intakes.map(v=>[v.machine,v.arm,v.below])))
      }
      nodes.push(node('p',tr('起点 ','Start ')+percent(t.start)+tr('，抵达 ',', arrival ')+percent(t.arrival)+tr('，剩余 ',', time left ')+fmt(t.remaining_seconds)+tr(' 秒。运输 ',' s. Travel ')+fmt(t.travel_seconds)+tr(' 秒，批量等待 ',' s, batch wait ')+fmt(t.waiting_seconds)+tr(' 秒，满带约 ',' s, full belt about ')+fmt(t.full_belt_seconds)+tr(' 秒。',' s. ')))
      if(t.controls?.length)nodes.push(table([tr('按需生产设备编号','On-demand machine ID'),tr('读带位置编号','Belt reader ID'),tr('低于此库存时开机','Run below this stock')],t.controls.map(c=>[c.machine,c.reader,c.below])))
      const q=t.research
      if(q){
        nodes.push(node('p',tr('研究目标折合满鲜 ','Research target in fresh packs: ')+fmt(q.equivalent_rate)+tr(' 个/秒。当前供料需求 ','/s. Required supply: ')+fmt(q.required_rate)+tr(' 个/秒，入口最低新鲜度 ','/s, minimum inlet freshness ')+percent(q.minimum_entry)+tr('。','.')))
        nodes.push(table([tr('入口新鲜度','Inlet freshness'),tr('需要供给 / 秒','Required supply / s'),tr('当前运力与上限','Current capacity and limits')],q.curve.map(x=>[percent(x.entry),x.required_rate?fmt(x.required_rate):tr('抵达前过期','Expires before arrival'),x.feasible?tr('可满足','Sufficient'):tr('不足','Insufficient')])))
      }
    }
    if(r.cleanup?.length)nodes.push(node('p',tr('清理口需保持畅通，过期物品不计入计划交付。','Keep removal outlets clear. Expired items do not count toward delivery.')),table([tr('清理物','Spoil result'),tr('出口','Outlet'),tr('行','Row'),tr('列','Column')],r.cleanup.map(q=>[label(q.item),sides[q.edge],q.row,q.column])))
  }
  if(r.variability){
    const v=r.variability,seconds=q=>q==null?'—':fmt(q)+tr(' 秒',' s')
    nodes.push(node('h3',tr('随机产出与库存 · ','Random output and inventory · ')+v.seconds+tr(' 秒',' s')),
      node('p',tr('按规划速度连续生产，计算产出总量的标准差。平均供需相等时，有限缓存仍有断料和积压风险。','Total output deviation at planned rates. Even with equal mean supply and demand, a finite buffer may run empty or fill up.'),'note'),
      table([tr('物料','Material'),tr('产量标准差','Output std. deviation'),tr('可用库存上限','Usable capacity'),tr('持续最低产量下从满到空','Full to empty at minimum output'),tr('持续最高产量下从空到满','Empty to full at maximum output')],
        Object.entries(v.materials).map(([k,t])=>[label(k),fmt(t.deviation),fmt(t.buffer),seconds(t.empty_from_full_seconds),seconds(t.full_from_empty_seconds)])),
      node('p',tr('按停料阈值、箱容量或带位估算。两种极端情况仅用于比较，冷启动没有预填库存。','Based on cutoff thresholds, chest capacity or belt slots. Extremes are for comparison. Cold starts have no prefilled inventory.'),'note'))
    for(const t of v.covariance)nodes.push(node('p',label(t.a)+tr(' 与 ',' and ')+label(t.b)+tr(' 每次常规完工的协方差为 ',' have covariance per regular craft of ')+fmt(t.normal)+tr('。','.')))
  }
  if(r.delivery_timing){
    const t=r.delivery_timing
    nodes.push(node('h3',tr('多级物流估算','Production and transport estimates')))
    if(t.truncated)nodes.push(node('p',tr('达到事件上限，未使用部分结果选型。','Event limit reached. Partial results were excluded from ranking.'),'note'))
    else{
      nodes.push(node('p',tr('从空线启动。第 ','From empty, after ')+fmt(t.warmup_seconds)+tr(' 秒起观察 ',' s of warm-up, observed for ')+fmt(t.window_seconds)+
        tr(' 秒。缺料时各入口均按计划的 ',' s. Limited input is ')+fmt(100*t.supply_fraction)+tr('% 供料。仅为估算，实际产量以游戏为准。','% of plan. Actual output may vary.'),'note'),
        table([tr('产物','Product'),tr('首件（秒）','First (s)'),tr('目标 / 秒','Target / s'),tr('满供 / 秒','Full / s'),tr('缺料 / 秒','Limited / s'),tr('满供成品库存变化','Finished stock change at full supply')],
          Object.entries(t.nominal.deliveries).map(([k,v])=>[label(k),v.first_seconds==null?'—':fmt(v.first_seconds),fmt(v.reference_per_second),
            fmt(v.delivered_per_second),fmt(t.limited.deliveries[k].delivered_per_second),fmt(v.unshipped_change)])),
        node('p',t.recovered_by_seconds!=null?tr('恢复满供后 ','Within ')+fmt(t.recovered_by_seconds)+
          tr(' 秒内，所有出口至少有一个共同窗口达到目标。',' s of restoring supply all outlets met their targets in the same window.'):
          tr('恢复供料后的观察期内，未见所有出口同时达标。','No window met all targets after supply was restored.'),'note'))
      const pair=t.nominal.adjacent
      if(pair){
        const status={
          balanced:tr('两段均达标，库存收支平衡。','Both windows met their targets with balanced inventory.'),
          window_shift:tr('交付跨窗，合计达标，库存收支平衡。','Deliveries crossed the window boundary. Combined targets were met with balanced inventory.'),
          below_both:tr('同一产物连续两段未达标。','The same product missed its target in both windows.'),
          unsettled:tr('尚不能确认供需稳定。','Steady flow is still uncertain.')
        }
        nodes.push(node('p',tr('满供最低交付率 ','Lowest full-supply delivery ')+fmt(100*t.nominal.minimum_fulfillment)+
          tr('%，连同前一段共 ','%. Including the preceding window, over ')+fmt(pair.duration_seconds)+
          tr(' 秒为 ',' s it was ')+fmt(100*pair.minimum_fulfillment)+tr('%。','%. ')+status[pair.status],'note'))
        if(pair.status==='below_both'&&pair.split_wait_material)nodes.push(node('p',label(pair.split_wait_material)+
          tr('　两段都出现同一库存的一个出口多取、另一个少取。少取的一侧也有机器等料。',
            '  In both windows, one outlet drew more than planned and another drew less from the same inventory. A machine on the latter route also waited for this item.'),'note'))
        const short=Object.entries(t.nominal.deliveries).filter(([,v])=>v.window_deficit>0)
        if(short.length)nodes.push(table([tr('产物','Product'),tr('本段交付','Delivered'),tr('机械臂持有量变化','In hands Δ'),
          tr('带上变化','On belts Δ'),tr('机内变化','In machines Δ'),tr('箱内变化','In chests Δ')],short.map(([k,v])=>
          [label(k),fmt(v.window_delivered),fmt(v.hand_change),fmt(v.belt_change),fmt(v.machine_change),fmt(v.store_change)])))
      }
    }
  }
  if(r.simulation){
    const t=r.simulation,u=r.runtime_selection
    nodes.push(node('h3',tr('离散事件模拟 · ','Discrete event simulation · ')+t.seconds+tr(' 秒',' s')),
      node('p',count(t.machines,' 台设备','machine')+tr('，种子 ',', seed ')+t.seed+tr('，',', ')+count(t.events,' 个事件','event')+tr('。','. ')+(t.requires_charge?tr('仅投入声明的启动量。','Only the declared initial charge was added. '):tr('从空线启动。','Started empty. '))+
        tr('按物料汇总库存和在途量，假定清理口畅通。样本不能替代实机验收。','Inventory and items in transit are pooled by material. Removal outlets are assumed clear. Samples cannot replace in-game acceptance.'),'note'))
    const cold=t.phases?.[0]?.startup_observation
    if(cold)nodes.push(node('p',tr('启动观察 · ','Startup observation · ')+fmt(cold.seconds)+tr(' 秒时完成首批的机器数 ',' s, machines with first batch completed ')+cold.machines_finished+' / '+t.machines))
    if(t.effective_loss_seconds!=null)nodes.push(node('p',tr('按交付缺口折算 · 启动损失 ','Equivalent delivery loss · Startup ')+fmt(t.startup_loss_seconds)+tr(' 秒，稳态损失 ',' s, steady operation ')+fmt(t.steady_loss_seconds)+tr(' 秒。',' s.')))
    if(t.truncated)nodes.push(node('p',tr('达到事件上限，已排除未跑完的样本。计划 ','Event limit reached. Incomplete samples excluded. Planned ')+t.requested+tr(' 次，完成 ',', completed ')+t.trials+tr(' 次。','. ')))
    if(t.first_batch_seconds!=null)nodes.push(node('p',tr('自动积累首批原料平均用时 ','Mean time to accumulate the first charge: ')+fmt(t.first_batch_seconds)+tr(' 秒。',' s. ')))
    nodes.push(node('p',t.steady+' / '+count(t.trials,' 次','sample')+tr('进入持续观察',' reached steady observation')+(t.ramp_seconds!=null?tr('，平均准备时间 ',', mean preparation time ')+fmt(t.ramp_seconds)+tr(' 秒。',' s. '):tr('。','.'))+
      (t.steady<t.trials?tr('其余样本在 ','Other samples did not start within ')+fmt(t.cold_limit)+tr(' 秒内未完成启动。',' s.'):'')))
    if(t.steady)nodes.push(node('p',tr('有断料 ','Starvation ')+t.shortage+tr(' 次，堵料 ',', blockage ')+t.blocked+tr(' 次，过期 ',', spoilage ')+t.spoiled+tr(' 次。发生恢复 ','. Recovery ')+t.recovered+tr(' 次，结束时仍有等待 ',', still waiting at end ')+t.pending+tr(' 次。均按样本计。','. Counts are per sample.')),
      table([tr('物料','Material'),tr('断料样本','Starved samples'),tr('堵料样本','Blocked samples'),tr('最长等待（秒）','Longest wait (s)'),tr('峰值库存','Peak stock'),tr('模拟交付 / 秒','Simulated delivery / s')],
        Object.entries(t.materials).map(([k,v])=>[label(k),v.shortage,v.blocked,fmt(v.longest_seconds),fmt(v.peak),v.delivered_per_second==null?'—':fmt(v.delivered_per_second)])))
    if(t.restart?.hatch_risk)nodes.push(node('p',tr('停机试验出现孵化风险，无法确认安全恢复。','The pause exposed a hatching risk. Safe recovery is unverified.'),'warn'))
    if(t.restart)nodes.push(node('p',tr('另测暂停取料 ','Additional pickup pause of ')+fmt(t.restart.pause_seconds)+tr(' 秒。',' s. ')+
      (t.restart.truncated?tr('未完成恢复观察。','Recovery observation incomplete.'):tr('过期约 ','About ')+fmt(t.restart.expired)+tr(' 件，恢复需求后',' items expired. When demand resumed, ')+(t.restart.restarted?tr('已重新取料。','pickup restarted.'):tr('未观察到全部恢复。','full recovery was not observed.')))))
    if(u?.compared?.some(x=>x.pools)){
      const why={selected:tr('已选用','Selected'),incomplete_observation:tr('观察未完成','Incomplete observation'),incomplete_reference:tr('基准观察未完成','Incomplete reference'),
        risk_regression:tr('运行风险增加','Higher risk'),different_evidence:tr('观察条件不同','Different conditions'),economic_tradeoff:tr('综合代价更高','Higher combined cost'),
        no_dynamic_gain:tr('未改善交付','No delivery gain'),safer_alternative:tr('另有更稳定的方案','Safer alternative'),lower_combined_loss:tr('另有综合损失更低的方案','Lower combined loss elsewhere')}
      for(const x of u.compared){
        const loss=x.steady_loss_seconds!=null?tr('稳态损失 ','Steady loss ')+fmt(x.steady_loss_seconds)+' s · ':''
        const probe=x.startup_observation
        const start=x.ramp_seconds!=null?tr('准备 ','Ready in ')+fmt(x.ramp_seconds)+' s · ':
          probe?tr('启动观察 ','Startup observation ')+fmt(probe.seconds)+' s · '+count(probe.machines_finished,' 台已完工','machine with a completed batch','machines with a completed batch')+' · ':''
        const reason=x.worse?.length===1&&x.worse[0]==='steady_loss_seconds'?tr('稳态交付缺口更大','Larger steady delivery deficit'):why[x.reason]
        nodes.push(node('p',tr('候选 ','Candidate ')+x.id+' · '+x.pools+tr(' 个回流库存区 · ',' return pools · ')+x.body_area+tr(' 格 · ',' tiles · ')+start+loss+(reason||'')))
      }
    }
    if(u)nodes.push(node('p',tr('复核 ','Checked ')+count(u.compared.length,' 个候选','candidate')+tr('。','. ')+(u.changed?tr('按启动和库存表现调整了推荐。','Recommendation adjusted for startup and inventory.'):tr('保留面积和工时综合推荐。','Kept the area and construction work recommendation.')),'note'))
  }
  constructionReport(r,nodes)
  if(r.retention?.length){
    nodes.push(node('h3',tr('厂内优先','Internal priority')),table([tr('物料','Material'),tr('读数位置','Reader location'),tr('保留量','Reserve'),tr('外排条件','Discharge condition')],r.retention.map(v=>[
      label(v.material),tr('第 ','Row ')+v.row+tr(' 行，第 ',', column ')+v.column+tr(' 列',''),v.open_above?fmt(v.minimum):'—',
      v.growth?tr('每累计 ','Every ')+v.growth.period+tr(' 次完工可提前供应一手，库存高于 ',' crafts, one hand can be supplied early. Above ')+fmt(v.open_above||v.consume_above)+tr(' 后放开供应',' allow unrestricted supply'):
      v.open_above?tr('库存 > ','Stock > ')+fmt(v.open_above):tr('回收优先，按需补料','Recycle first, replenish on demand')])))
    const banks=r.retention.filter(v=>v.chest)
    if(banks.length)nodes.push(node('h3',tr('缓冲箱','Buffer chests')),table(
      [tr('物品','Item'),tr('箱子','Chest'),tr('数量','Count'),tr('每箱槽数','Slots per chest'),tr('每格件数','Items per slot'),tr('总容量','Total items')],
      banks.map(v=>[label(v.material),label(v.chest.name)+' · '+label(v.chest.quality),v.boxes.length,v.chest.slots,v.chest.per_slot,v.capacity])))
    for(const v of r.retention){
      if(v.belt_reader)nodes.push(node('p',label(v.material)+tr(' 回流带末端的机器先启动，其余 ',' · The machine at the end of the return belt starts first. The other ')+v.stages.length+tr(' 台按箱内和带上库存依次取料。',' machines take turns based on chest and belt inventory.'),'note'))
      if(v.accumulation){
        const a=v.accumulation
        nodes.push(node('p',tr('自动积累 ','Auto-accumulate ')+label(a.material)+' × '+a.batch+tr('。目标 ','. Target ')+(100*a.target).toFixed(6)+tr('%，','%. ')+fmt(a.rolls)+
          tr(' 次抽取内攒够的概率为 ',' draws give a startup probability of ')+(100*a.success).toFixed(6)+tr('%。为 ','%. Reserve for ')+label(v.material)+tr(' 预留至少 ',' · at least ')+fmt(a.required)+tr(' 件空间，共 ',' items in ')+count(v.boxes.length,' 个缓冲箱','buffer chest','buffer chests')+tr('。','.'),'note'))
      }
      if(v.stop_at)nodes.push(node('p',label(v.material)+tr(' 库存达到 ',' · At inventory ')+fmt(v.stop_at)+tr(' 时停止补料，降到该值以下自动恢复。',', replenishment stops and resumes below that level.'),'note'))
    }
  }
  if(r.surplus_output){
    nodes.push(node('h3',tr('副产物集中外排 · ','Grouped byproducts · ')+(r.surplus_output==='top-right'?tr('右上角','Top right'):tr('右下角','Bottom right'))),
      table([tr('物料','Material'),tr('出料边','Exit side'),tr('行','Row'),tr('列','Column'),tr('出口流量 / 秒','Outlet flow / s')],r.ports.filter(v=>v.surplus).map(v=>[
        label(v.net??v.item)+(v.combined?tr('（含成品）',' (including products)'):''),sides[v.edge],v.row,v.column,fmt(v.required_rate)])),
      node('p',tr('请按出口流量持续接收，避免副产物堵塞生产线。','Keep collecting at the outlet rate so byproducts cannot block production.'),'note'))
  }
  if(r.topology){
    const t=r.topology
    nodes.push(node('h3',tr('物料带布局','Belt layout')),
      node('p',fmt(t.steps)+tr(' 格路径 · ',' tiles of travel · ')+fmt(t.turns)+tr(' 处转弯 · ',' turns · ')+fmt(t.underground_pairs)+tr(' 对地下带',' underground pairs')),
      node('p',count(t.internal_belts,' 条厂内独立带路','internal belt circuit')+' · '+count(t.trunks,' 条分支主干','trunk')+' · '+count(t.takeoffs,' 处取料口','takeoff'),'note'))
    if(t.shared_belt_assets)nodes.push(node('p',tr('两种物料分左右两侧共用 ','Two ingredients share ')+fmt(t.shared_belt_assets)+
      tr(' 个传送带实体，建造清单只计一次。',' belt entities on opposite lanes. Each is counted once in construction.'),'note'))
  }
  if(r.beacons){
    const b=r.beacons
    nodes.push(node('h3',tr('插件塔覆盖','Beacon coverage')),
      node('p',b.count+tr(' 座插件塔 · ',' beacons · ')+b.modules+tr(' 个塔内插件 · ',' beacon modules · ')+b.tiles+tr(' 格 · ',' tiles · ')+fmt(b.watts/1e6)+' MW'),
      node('p',b.machines+tr(' 台设备共受 ',' machines receive ')+b.connections+tr(' 次影响，每座塔平均服务 ',' beacon effects. Machines per beacon: mean ')+fmt(b.average)+tr(' 台，最多 ',', max ')+b.maximum+tr(' 台。点击布局中的插件塔或机器可查看对应关系。','. Select a beacon or machine in the layout to see coverage.'),'note'),
      table([tr('工序','Step'),tr('规划台数与覆盖','Planned machines and coverage'),tr('实际覆盖分布','Actual coverage'),tr('计划批/分','Planned crafts/min'),tr('可用批/分','Available crafts/min')],b.lines.map(line=>[label(line.recipe),count(line.planned_machines,' 台','machine')+' × '+count(line.reference,' 塔','beacon'),
        line.coverage.map(c=>count(c.hits,' 塔','beacon')+' × '+count(c.machines,' 台','machine')).join(tr('、',', ')),fmt(line.planned*60),fmt(line.capacity*60)])))
  }
  if(r.beacons&&r.topology)nodes.push(node('p',tr('仅覆盖一台机器的插件塔有 ','Beacons serving one machine · ')+r.topology.single_beacons+tr(' 座。',''),'note'))
  if(stats.expected_products.length)nodes.push(node('p',stats.expected_products.map(label).join(tr('、',', '))+tr(' 产量有波动，静态复核按长期平均值计算。',' has variable output. Static verification uses long-term averages.'),'note'))
  if(assessment.mode==='static')nodes.push(node('p',tr('仅核对稳态生产合同。启动、堵塞与库存波动需要实测。','Static checks cover steady production only. Test startup, congestion and inventory fluctuations in the game.'),'note'))
  const ports=r.ports.filter(v=>v.role==='input')
  for(const v of r.input_balance||[])nodes.push(node('p',label(v.material)+' · '+v.count+tr(' 口均分，每口计划 ',' equal inlets, each planned at ')+fmt(v.per_port)+tr(' /s，计划最大偏差 ',' /s, maximum planned deviation ')+fmt(v.max_deviation)+' /s'+
    (v.measured_deviation!=null?tr('，实测最大偏差 ',', maximum measured deviation ')+fmt(v.measured_deviation)+' /s':'')+tr('。','.')))
  const metered=ports.some(v=>v.measured_rate!=null)
  const side=v=>sides[v.edge]+(!v.row?'':['left','right'].includes(v.edge)
    ?tr(' · 第 '+v.row+' 行',' · row '+v.row)
    :tr(' · 第 '+v.column+' 列',' · column '+v.column))+(v.lane==='left'?tr(' · 左带道',' · left lane'):v.lane==='right'?tr(' · 右带道',' · right lane'):'')
  if(ports.length)nodes.push(node('h3',tr('原料入口','Material inlets')),table([tr('原料','Input'),tr('进料边','Entry side'),tr('计划 / 秒','Planned / s'),...(metered?[tr('实测 / 秒','Measured / s')]:[]),tr('入口运量','Inlet capacity'),tr('续接','Continuation')],
    ports.map(v=>[label(v.net??v.item),side(v),fmt(v.required_rate),...(metered?[v.measured_rate!=null?fmt(v.measured_rate):'—']:[]),v.capacity?fmt(v.capacity)+(v.stack_height?tr('（',' (')+v.stack_height+tr(' 层）',' layers)'):''):tr('管道','Pipe'),
      v.continuation?sides[v.continuation.edge]+tr('出 · ',' out · ')+v.continuation.copies+tr(' 座',' copies'):'—'])))
  for(const v of ports)if(v.full_speed_draw!=null){
    const excess=v.full_speed_excess>1e-7?tr('，超过入口运力 ',', exceeding inlet capacity by ')+fmt(v.full_speed_excess)+'/s':''
    nodes.push(node('p',label(v.net??v.item)+' · '+side(v)+tr(' · 按当前分配同时满速取料约 ',' · Estimated draw at simultaneous full speed ')+fmt(v.full_speed_draw)+'/s'+excess))
  }
  if(r.adjustable_arms)nodes.push(node('p',tr('可调机械臂 ','Adjustable inserters: ')+r.adjustable_arms+tr(' 只，转角 ≤90° 的有 ',', of which ≤90°: ')+r.arms_le_90+tr(' 只，其中 ≤45° 的有 ',', including ≤45°: ')+r.arms_le_45+tr(' 只。','.')))
  if(r.direct_transfers){
    const d=r.direct_transfers
    nodes.push(node('p',tr('机器直插 ','Direct inserters: ')+d.count+tr(' 只，转角 ≤90° 的有 ',', of which ≤90°: ')+d.le_90+tr(' 只，计划合计 ',', planned total ')+fmt(d.rate)+tr(' 件/s。',' items/s.')))
  }
  if(r.startup?.length){
    nodes.push(node('h3',tr('一次性启动投料','One-time startup charge')))
    const boxes=new Map()
    for(const v of r.startup){
      if(v.kind==='fluid'){
        nodes.push(node('p',label(v.material)+tr(' · 顶边左起第 ',' · Top edge, from left: tile ')+v.column+tr(' 格，',', ')+fmt(v.temperature)+tr(' °C。罐内达到 ',' °C. Stop the pump at ')+v.threshold+tr(' 后停泵，含 ',' in the tank, including ')+fmt(v.margin)+tr(' 余量。实际投料还包括管网与机器存量。停泵后请断开外源。',' reserve. Actual input also fills pipes and machines. Disconnect the external source after the pump stops.')))
      }else{
        const key=v.material+'/'+v.count
        if(!boxes.has(key))boxes.set(key,{...v,n:0})
        boxes.get(key).n++
      }
    }
    const net=r.startup_network
    const location=v=>tr('第 '+v.column+' 列、第 '+v.row+' 行','column '+v.column+', row '+v.row)
    if(net){
      nodes.push(node('p',tr('蓝图自带 ','The blueprint includes ')+count(net.roboports.length,' 座机器人指令平台','roboport')+tr('。按左上角起算，在','. Measured from the top left, at ')+location(net)+tr('的被动供货箱放入下列启动料，在',' place the startup items in the passive provider chest. At ')+location(net.robot_entry)+tr('的平台放入 ',' place in the roboport: ')+count(net.robots,' 架物流机器人','logistic robot')+tr('。','.')))
      nodes.push(node('p',tr('无需厂外物流覆盖。如需保持独立，请让本厂物流区与其他物流网分开。','No external logistics coverage is needed. Keep this network separate from neighboring networks to preserve isolation.'),'note'))
    }
    for(const v of boxes.values()){
      const total=v.count*v.n
      const action=v.mode==='request'?tr('集中供货箱共放 ','Place a total of ')+total+tr(' 件，自动配送到 ',' items in the provider chest for automatic delivery to ')+v.n+tr(' 个申请箱。',' requester chests.'):
        v.n===1?tr('左上角起算，','From the top left, ')+location(v)+tr('的启动箱放 ',': add to the startup chest ')+total+tr(' 件。',' items.'):
        count(v.n,' 个启动箱','startup chest')+tr('，每箱 ',' × ')+count(v.count,' 件','item')+tr('，共 ',', total ')+count(total,' 件','item')+tr('。用「定位启动投料」查看各箱。','. Choose Find startup charges to locate each chest.')
      nodes.push(node('p',label(v.material)+' · '+action+startupReason(v)))
    }
  }
  if(r.reserves.length)nodes.push(node('h3',tr('库存反馈','Inventory feedback')),...r.reserves.map(v=>node('p',
    label(v.fluid)+tr(' · 读数高于 ',' · Above ')+fmt(v.minimum)+tr(' 时允许 ',', allow ')+v.consumers.length+tr(' 台设备消耗余量',' machines to use surplus')+
    (v.meters?.length?tr('，其中 ',', of which ')+v.meters.length+tr(' 台还按计划加工速率取料。',' also draw at the planned rate.'):''))))
  const branches=r.branch_flows.map(b=>[label(b.key),b.splitter,b.balanced?tr('均分','Equal split'):tr('支路优先','Branch priority'),fmt(b.incoming),fmt(b.rate),fmt(b.onward)])
  if(branches.length)nodes.push(node('h3',tr('分流器负载 / 秒','Splitter load / s')),table([tr('物料','Material'),tr('实体','Entity'),tr('分配','Policy'),tr('流入','Incoming'),tr('支路','Branch'),tr('继续供给','Onward')],branches))
  if(assessment.mode!=='static'&&last[assessment.mode]){
    nodes.push(node('h3',modeName[assessment.mode]))
    for(const [i,v] of assessment.attempts.entries()){
      nodes.push(node('p',tr('第 ','Row ')+(i+1)+tr(' 次 · 主体 ',' checks · Main area ')+v.body_area+tr(' 格 · ',' tiles · ')+(v[assessment.mode]?.passed?tr('通过','Passed'):tr('未通过','Failed'))))
      for(const text of [...(v[assessment.mode]?.errors||[]),...(v.control?.errors||[])])nodes.push(node('p',text))
    }
    if(last[assessment.mode].windows)nodes.push(table([tr('窗口','Window'),tr('产品','Product'),tr('净产 / 秒','Net / s'),tr('交付 / 秒','Delivered / s')],last[assessment.mode].windows.flatMap((v,i)=>keys(r.targets).map(k=>[i+1,label(k),fmt(v.net_manufactured?.[k]||0),fmt(v.delivered?.[k]||0)]))))
  }
  const grid=r.power
  const actual=fmt(r.body_span[0]/r.body_span[1])
  const requested=r.shape?.target
  const sh=requested?tr('目标 ','Target ')+fmt(requested)+tr(' ∶ 1，',' ∶ 1, ')+(r.shape.band?tr('超出首选比例区间','Outside preferred ratio'):tr('位于首选比例区间','Within preferred ratio')):tr('自动紧凑','Auto compact')
  nodes.push(node('h3',tr('实际外形','Actual shape')),node('p',tr('主体 ','Main area ')+r.body_span.join(' × ')+' · '+fmt(r.body_area)+tr(' 格 · 宽高比 ',' tiles · Ratio ')+actual+' ∶ 1'+(r.shape?'　'+sh:'')))
  nodes.push(node('p',tr('完整蓝图 ','Full blueprint ')+r.width+' × '+r.height+' · '+fmt(r.area)+tr(' 格 · ',' tiles · ')+fmt(r.entities)+tr(' 个实体',' entities')))
  nodes.push(node('p',tr('全部实体外框 ','All entities ')+r.occupied.join(' × ')+tr('，生产物流区 ',', production and transport ')+r.material_span.join(' × ')+tr('。主体不计物品入口专用地下带对及其标识，建造清单和拼接仍含入口。','. Main area excludes each item inlet\'s dedicated underground pair and marker. The bill and tiling still include inlets.'),'note'))
  nodes.push(node('h3',profile?tr('联合优化','Joint optimization'):tr('保存的设计','Saved design')),node('p',tr('供电设施 ','Power poles: ')+grid.poles+tr(' 个。','.')))
  if(profile?.diagnostics){
    const p=profile,d=p.diagnostics
    const times=[[tr('排布','Placement'),p.placement_us],[tr('管道','Pipes'),p.pipes_us],[tr('寻路引导','Guidance'),p.guide_us],
      [tr('详细布线','Routing'),p.detail_us],[tr('设备选型','Equipment'),p.equipment_us],[tr('供电','Power'),p.power_us],[tr('复核','Review'),p.review_us]]
    const hit=p.route_lookups?fmt(100*p.route_hits/p.route_lookups)+'%':'—'
    nodes.push(node('p',tr('各线程累计用时 · ','Combined worker time · ')+times.filter(([,v])=>v).map(([k,v])=>k+' '+fmt(v/1000)+' ms').join(' · ')),
      node('p',tr('寻路 ','Searches ')+fmt(p.routes)+tr(' 次 · 展开状态 ',' · States expanded ')+fmt(p.route_expansions)+tr(' 个 · 首轮路径缓存命中率 ',' · Initial route cache hit rate ')+hit+' ('+fmt(p.route_hits)+'/'+fmt(p.route_lookups)+')','note'),
      node('p',tr('延长布线 ','Extended routing ')+d.extended+tr(' 次 · 观察到停滞 ',' · Stalls observed ')+d.stalled+tr(' 次 · 跳过等价箱型 ',' · Equivalent chest choices skipped ')+p.equivalent_buffers_skipped+tr(' 种',''),'note'))
    if(d.routing_fixed_conflicts||d.routing_round_limited)nodes.push(node('p',tr('固定位置冲突 ','Fixed resource conflicts ')+d.routing_fixed_conflicts+tr(' 次 · 布线轮数用完 ',' · Routing round limit reached ')+d.routing_round_limited+tr(' 次',''),'note'))
    if(d.routing_work_limited)nodes.push(node('p',tr('达到单次寻路工作量上限的试排 ','Trials that reached the routing work limit ')+d.routing_work_limited+tr(' 次',''),'note'))
    if(d.bus_attempts)nodes.push(node('p',tr('多处分流试排 ','Multi-takeoff trials ')+d.bus_attempts+tr(' 次，其中因拥堵退出 ', ' · Blocked by congestion ')+d.bus_congested+tr(' 次',''),'note'))
    if(d.rejections.length)nodes.push(node('p',tr('各阶段淘汰原因 · ','Eliminations by stage · ')+d.rejections.map(x=>x.reason+' × '+x.count).join(' · '),'note'))
    const inputs=inletPlans(d)
    if(inputs)nodes.push(inputs)
  }
  if(profile)nodes.push(node('p',count(profile.partitions,' 种分组','grouping')+tr('，',', ')+count(profile.structures,' 种结构','structure')+tr('。试排 ','. Tried ')+count(profile.attempts,' 次','layout')+tr('，静态复核通过 ',', ')+profile.feasible_seen+tr(' 次，得到 ',' passed static checks, yielding ')+count(profile.unique_layouts,' 个不同布局','distinct layout')+tr('。共收录 ','. Kept ')+count(profile.valid,' 个候选','candidate')+tr('。','.')))
  if(profile?.paired_attempts)nodes.push(node('p',tr('其中成对排布试排 ','Paired layouts tried: ')+profile.paired_attempts+tr(' 次，收录 ',', with ')+count(profile.paired_valid,' 个候选','candidate')+tr('。已计入首轮预算。',' included. These trials count toward the first round budget.')))
  if(profile?.equipment_limited)nodes.push(node('p',tr('搜索预算内还有未试排的设备或机数组合。','Some equipment combinations or machine counts were not tried within this budget.')))
  if(profile?.allocation){
    const a=profile.allocation,c=profile.config
    nodes.push(node('p',(c.mode==='auto'?tr('自动','Auto'):tr('手动','Manual'))+' · '+count(a.budget,' 次预算','try','tries')+' · '+count(c.workers,' 个线程','thread')+tr(' · 每组上限 ',' · up to ')+count(profile.limit,' 台','machine')+tr(' · 种子 ',' per group · seed ')+c.seed))
    const modes={manual:tr('手动','Manual'),start:tr('起步','Start'),resume:tr('补样本','Resume'),repair:tr('修复','Repair'),refine:tr('细化','Refine'),explore:tr('探索','Explore'),balance:tr('均衡','Balance')}
    nodes.push(table([tr('轮次','Round'),tr('各起点策略与额度','Strategy and budget by start'),tr('试排 / 通过 / 新布局','Tried / passed / new'),tr('耗时','Time'),tr('依据','Reason')],a.rounds.map(t=>[t.round,t.limits.map((n,i)=>modes[t.modes[i]]+' '+n).join(' / '),[t.attempts,t.verified,t.new_layouts].join(' / '),fmt(t.elapsed_ms)+' ms',t.reason+(t.stop?tr('。','. ')+t.stop:'')])))
  }
  if(profile){
    const b=profile.branches
    nodes.push(node('p',tr('分组搜索中，','In group search, ')+count(b.sampled,' 个分支','branch','branches')+tr('达到样本要求，',' met the sample requirement and ')+b.incomplete+tr(' 个未达到。',' fell short. ')+count(b.scanned,' 个分支','branch','branches')+tr('扫完了当前机位的一格平移和旋转，',' exhausted one-tile moves and rotations, and ')+b.budget_limited+tr(' 个用尽了分配的预算。',' used their full budget.')))
  }
  if(grid.installed)nodes.push(node('p',Object.entries(grid.installed).map(([k,n])=>label(k)+' × '+n).join(tr('、',', '))))
  if(r.exchange)nodes.push(node('p',tr('联合改线试探 ','Joint reroutes tried: ')+r.exchange.probes+tr(' 次，接受 ',', accepted ')+r.exchange.accepted+tr(' 次。','. ')))
  if(profile){
    const config=profile.config
    nodes.push(node('h3',tr('编译耗时','Compilation time')),node('p',fmt(profile.total_ms)+tr(' ms · 物理搜索 ',' ms · Physical search ')+fmt(profile.native_ms)+' ms · '+guideName[config.guide]))
    if(profile.guide_jobs)nodes.push(node('p',count(profile.guide_jobs,' 组反向距离','reverse distance field')+tr('，剪除 ','. Pruned ')+count(profile.guide_prunes,' 条不可行连接','infeasible connection')+tr('。','.')))
  }
  nodes.push(node('p',tr('实体签名 ','Entity signature ')+r.sig,'note'))
  dialog(state.result.rechecking?tr('上次验收报告 · 本次复核未完成','Previous acceptance · Current verification incomplete'):tr('验收报告','Acceptance report'),...nodes)
}
async function blueprint(){
  if(!deliverable())throw Error(tr('请在复核通过后取图','Wait for verification to pass before taking the blueprint'))
  const result_id=state.result.result_id
  const reply=await api('blueprint',{result_id})
  if(reply.result_id!==result_id||!reply.code.startsWith('0'))throw Error(tr('蓝图与本次结果不一致','Blueprint does not match this result'))
  return reply.code
}
function download(text,ext,name=$('title').textContent,version=client.version){
  const a=node('a')
  const url=URL.createObjectURL(new Blob([text],{type:ext.endsWith('txt')?'text/plain':'application/json'}))
  a.href=url;a.download=(name+'-FCC-'+version).replace(/[\\/:*?"<>|]/g,'_')+ext
  a.click();setTimeout(()=>URL.revokeObjectURL(url),4000)
}
function save(){
  const list=[[tr('导入的生产计划','Imported production plan'),'.input.json',state.raw?()=>state.raw:state.source]]
  if(state.result){
    if(deliverable())list.push([tr('蓝图字符串','Blueprint string'),'.txt',blueprint])
    list.push([tr('生产 IR','Production IR'),'.production.json',state.view.design.production],[tr('可重放的物理设计','Replayable physical design'),'.synthesis.json',()=>state.view.document],
      [state.result.rechecking?tr('上次验收记录 · 本次未完成','Previous acceptance · Current run incomplete'):tr('验收与搜索记录','Acceptance and search log'),'.assessment.json',{...state.result.assessment,summary:state.result.summary,profile:state.view.profile,frontier:state.view.frontier,rechecking:state.result.rechecking}])
  }
  dialog(tr('导出到本机','Export locally'),...list.map(([title,ext,get])=>{
    const b=action(title,()=>{ $('dialog').close();guard(async()=>download(typeof get==='function'?await get():JSON.stringify(get,null,2),ext)) })
    b.append(node('small',ext));return b
  }))
}
async function read(file){
  if(!file)throw Error(tr('请选择计划文件','Choose a plan file'))
  if(file.size>64*1024*1024)throw Error(tr('超过 64 MiB 文件上限','Exceeds the 64 MiB file limit'))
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
$('settings').addEventListener('invalid',e=>{
  const section=e.target.closest('fieldset > section');if(section)openTab(section.id)
  const panel=e.target.closest('details');if(panel)panel.open=true
},true)
$('settings').onsubmit=e=>{e.preventDefault();guard(()=>submit(false))}
$('accept').onchange=()=>lock(state.busy)
$('reset').onclick=()=>{fill();change();notify(tr('已还原导入时的编译设置','Restored the imported settings'))}
$('tabs').onclick=e=>{if(e.target.dataset.tab)openTab(e.target.dataset.tab)}
$('physical').onclick=()=>setView('physical')
const library=blueprintLibrary({api,download})
$('history').onclick=()=>library.open()
$('compare').onclick=()=>library.current(state.plan,state.view.layout,state.result,deliverable()?blueprint:null)
$('graph').onclick=()=>setView('graph')
$('less').onclick=()=>board.zoom(.8)
$('more').onclick=()=>board.zoom(1.25)
$('fit').onclick=()=>board.fit()
$('power').oninput=$('highlight').onchange=()=>board.decorate($('power').checked,$('highlight').value)
$('verify').onclick=()=>guard(()=>submit(true))
$('report').onclick=report
$('copy').onclick=()=>guard(async()=>{await navigator.clipboard.writeText(await blueprint());notify(tr('蓝图已复制，可在游戏中导入','Blueprint copied. Import it in the game'))})
$('save').onclick=save
$('close').onclick=()=>$('dialog').close()
$('help').onclick=()=>dialog(tr('在本机编译蓝图','Compile blueprints locally'),
  node('p',tr('导入 Factory Planner 实测快照或 FactoryCC 生产 IR。拖入已保存的物理设计即重放并复核原布局。再次点击编译会从生产计划重新搜索。','Import a measured Factory Planner snapshot or FactoryCC production IR. Drop in a saved design to replay and verify it. Compiling again starts a new search from the production plan.')),
  node('p',tr('在「进料」中为每种原料选边。贯通带会保留入口速度，按整厂间距拼接时，每座仍需独立供电并收取成品。','Choose a side for each material under Inputs. Through belts keep their inlet speed. When tiling at full factory spacing, power each copy and collect its outputs separately.')),
  node('p',tr('选择「编译蓝图」，通过复核后可复制或导出。使用鼠标滚轮缩放、拖动平移，按 0 适应画布。','Select Compile blueprint. Once verification passes, copy or export the blueprint. Scroll to zoom, drag to pan and press 0 to fit.')),
  node('p',tr('网页与求解器均在本地运行。已采集的计划可以离线编译，无需启动游戏。FB 实测需单独配置评测环境。有启动投料的计划使用冷启动。','Both the web app and solver run locally. You can compile snapshots offline with the game closed. FactoryBench requires a separate environment. Plans with an initial charge use a cold start.')))
$('open').onclick=()=>$('file').click()
$('file').onchange=()=>{const f=$('file').files[0];$('file').value='';if(f)guard(()=>read(f))}
const example=async()=>importPlan(await (await fetch('/example.json')).text(),true)
$('sample').onclick=()=>guard(example)
window.addEventListener('dragover',e=>{e.preventDefault();if(!state.busy)$('drop').hidden=false})
window.addEventListener('dragleave',e=>{if(!e.relatedTarget)$('drop').hidden=true})
window.addEventListener('drop',e=>{e.preventDefault();$('drop').hidden=true;if(!state.busy)guard(()=>read(e.dataTransfer.files[0]))})
guard(async()=>{
  state.cap=await api('hello',{web_version:client.build,api:client.api,requires:requiredOps})
  state.session=state.cap.session
  $('backend').textContent=tr('本机服务已连接 · C++ ','Local backend connected · C++ ')+state.cap.version;$('backend').classList.add('live')
  $('backend').title='API '+client.api+'\nFactoryCC '+state.cap.build+'\nWeb '+client.build+'\n'+state.cap.commit
  const saved=/^#history(?:\/([a-f0-9]{32}))?$/.exec(location.hash)
  if(saved)await library.open(saved[1])
  else await example()
})
