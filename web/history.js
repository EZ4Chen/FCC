import {locale,tr} from './locale.js'
import {Board,label} from './drawing.js'

const $=id=>document.getElementById(id)
function make(tag,cls,caption){
  const el=document.createElement(tag)
  if(cls)el.className=cls
  if(caption!=null)el.textContent=caption
  return el
}
const stamp=new Intl.DateTimeFormat(locale,{year:'numeric',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',hourCycle:'h23'})
function localDay(ms){
  const d=new Date(ms)
  return [d.getFullYear(),String(d.getMonth()+1).padStart(2,'0'),String(d.getDate()).padStart(2,'0')].join('-')
}
const nameOf=row=>row.products.includes(row.title)?label(row.title):row.title
const check={static:tr('静态复核','Static check'),warm:tr('热启动','Warm start'),cold:tr('冷启动','Cold start')}

// Reuse both renderers. Each canvas owns its viewport, selection and hover.
// History never imports a plan into the live editor or changes a job ID.
export function blueprintLibrary({api,download}){
  const modal=$('library'),pair=$('pair'),list=$('shelfList'),query=$('lookup')
  const copy=$('historyCopy'),save=$('historySave')
  let index=[],active='',epoch=0,readCode=null,version
  function pane(title,key){
    const frame=make('div','pairFrame'),tools=make('div','pairTools')
    const pad=make('div','pairPad'),canvas=make('canvas','pairCanvas')
    canvas.tabIndex=0;canvas.setAttribute('aria-label',title)
    const tip=make('div','pairTip'),legend=make('div','pairLegend')
    tip.hidden=true
    const fit=make('button','',tr('适应画布','Fit')),minus=make('button','','−'),plus=make('button','','+')
    minus.setAttribute('aria-label',tr('缩小','Zoom out'));plus.setAttribute('aria-label',tr('放大','Zoom in'))
    const expand=make('button','wide',tr('展开','Expand'))
    tools.append(make('strong','',title),make('div','grow'),minus,fit,plus,expand)
    pad.append(canvas,tip);frame.append(tools,pad,legend);pair.append(frame)
    const board=new Board(canvas,tip,legend,fit)
    minus.onclick=()=>board.zoom(.8);plus.onclick=()=>board.zoom(1.25)
    fit.onclick=()=>board.fit()
    expand.onclick=()=>setWide(pair.dataset.wide===key?'':key)
    return {board,expand,frame,key}
  }
  const graph=pane(tr('生产关系','Production'),'graph')
  const layout=pane(tr('实体布局','Layout'),'layout')
  function setWide(key){
    pair.dataset.wide=key
    for(const pane of [graph,layout]){
      pane.frame.hidden=!!key&&key!==pane.key
      pane.expand.textContent=key?tr('双图对照','Both'):tr('展开','Expand')
    }
  }
  function notice(text=''){
    $('pairMessage').hidden=!text
    $('pairMessage').textContent=text
  }
  function clear(){
    ++epoch
    readCode=null
    copy.disabled=save.disabled=true
    pair.hidden=$('pairHead').hidden=true
    for(const {board} of [graph,layout]){
      board.scene=board.plan=board.focus=null
      board.hover.hidden=true
    }
    notice()
  }
  function show(title,info,plan,drawing,summary,code,createdWith){
    version=createdWith
    $('pairTitle').textContent=title
    $('pairTitle').title=title
    $('pairInfo').textContent=info
    pair.hidden=$('pairHead').hidden=false
    setWide('')
    for(const {board} of [graph,layout])board.resize()
    graph.board.graph(plan)
    layout.board.physical(plan,drawing,summary)
    readCode=code
    copy.disabled=save.disabled=!code
    notice()
  }
  async function deliver(toClipboard){
    const turn=epoch,from=readCode
    if(!from)return
    copy.disabled=save.disabled=true
    try{
      const code=await from()
      if(turn!==epoch)return
      if(toClipboard)await navigator.clipboard.writeText(code)
      else download(code,'.txt',$('pairTitle').textContent,version)
      if(turn===epoch)notice(toClipboard?tr('蓝图已复制，可在游戏中导入。','Copied. Import this blueprint in Factorio.'):tr('已导出蓝图字符串。','Blueprint exported.'))
    }catch(e){
      if(turn===epoch)notice(e.message)
    }finally{if(turn===epoch)copy.disabled=save.disabled=false}
  }
  copy.onclick=()=>deliver(true);save.onclick=()=>deliver(false)
  function visibleRows(){
    const word=query.value.trim().toLocaleLowerCase()
    return index.filter(row=>row.search.includes(word))
  }
  function mark(){
    for(const btn of list.children)btn.setAttribute('aria-pressed',String(btn.dataset.id===active))
  }
  async function select(id){
    clear()
    active=id;mark()
    const turn=epoch
    notice(tr('正在读取本地蓝图…','Opening local blueprint…'))
    try{
      const data=await api('history_view',{id})
      if(turn!==epoch)return
      const m=data.record
      if(m.id!==id)throw Error(tr('历史记录不匹配','History ID mismatch'))
      const info=[stamp.format(m.created_ms),m.source==='game'?tr('游戏','Game'):tr('网页','Web'),
        m.width+' × '+m.height,m.machines+tr(' 台机器',' machines'),check[m.mode],m.version].join('  ·  ')
      show(nameOf(m),info,data.plan,data.layout,data.summary,()=>data.code,m.version)
    }catch(e){
      if(turn===epoch){clear();notice(e.message)}
    }
  }
  function render(){
    const rows=visibleRows()
    const children=rows.map(row=>{
      const btn=make('button','shelfItem')
      btn.dataset.id=row.id
      const meta=make('span','shelfMeta')
      meta.append(make('span','',stamp.format(row.created_ms)),make('span','',row.width+' × '+row.height))
      const product=make('strong','',nameOf(row))
      product.title=product.textContent
      btn.append(product,meta)
      btn.onclick=()=>select(row.id)
      return btn
    })
    list.replaceChildren(...children)
    mark()
    return rows
  }
  query.oninput=()=>{
    const rows=render()
    if(!rows.length){
      clear();active=''
      notice(index.length?tr('没有匹配的蓝图','No matching blueprints'):tr('还没有保存的蓝图','No blueprints saved'))
    }else if(!rows.some(row=>row.id===active))select(rows[0].id)
  }
  async function refresh(preferred){
    clear()
    list.replaceChildren()
    index=[]
    const turn=epoch
    $('shelfFoot').textContent=''
    query.disabled=true
    try{
      const data=await api('history')
      if(turn!==epoch)return
      index=data.entries.map(row=>({...row,search:[row.title,nameOf(row),...row.products,...row.products.map(label),
        row.version,stamp.format(row.created_ms),localDay(row.created_ms)].join(' ').toLocaleLowerCase()}))
      $('shelfFoot').textContent=index.length+tr(' 条本地记录',' saved locally')+
        (data.enabled?'':tr(' · 自动保存已关闭',' · Autosave off'))+
        (data.skipped?' · '+data.skipped+tr(' 条无法读取',' unreadable'):'')
      const rows=render()
      const id=preferred||rows[0]?.id
      if(!id){notice(index.length?tr('没有匹配的蓝图','No matching blueprints'):
        tr('尚无记录。启用自动保存后，通过验收的编译结果会显示在这里。','Accepted compilations will appear here when autosave is enabled.'));return}
      if(!rows.some(row=>row.id===id)){notice(tr('未找到这条蓝图记录。','This saved blueprint was not found.'));return}
      await select(id)
      if(active===id)list.querySelector('[aria-pressed=true]')?.scrollIntoView({block:'nearest'})
    }catch(e){if(turn===epoch)notice(e.message)}
    finally{query.disabled=false}
  }
  function enter(history){
    clear();active=''
    $('shelf').hidden=!history
    $('libraryTitle').textContent=history?tr('蓝图历史','Blueprint history'):tr('双图对照','Side by side')
    if(!modal.open)modal.showModal()
  }
  $('historyClose').onclick=()=>modal.close()
  $('refreshHistory').onclick=()=>refresh(visibleRows().some(r=>r.id===active)?active:'')
  modal.onclose=()=>{
    clear();list.replaceChildren();index=[]
    if(location.hash.startsWith('#history'))window.history.replaceState(null,'',location.pathname+location.search)
  }
  return {
    open(id){enter(true);query.value='';return refresh(id)},
    current(plan,drawing,result,getCode){
      enter(false)
      const s=result.summary
      show($('title').textContent,[s.width+' × '+s.height,s.machines+tr(' 台机器',' machines'),check[result.assessment.mode],
        getCode?tr('验收通过','Passed'):tr('未通过或尚未完成','Not accepted')].join('  ·  '),plan,drawing,s,getCode)
    }
  }
}
