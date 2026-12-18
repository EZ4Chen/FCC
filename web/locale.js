export const locale=navigator.language.toLowerCase().startsWith('zh')?'zh-CN':'en'
export const tr=(zh,en)=>locale==='en'?en:zh

// Only translate declared interface text. Preserve controls, icons and
// imported names, including when an input label wraps a select element.
export function localizePage(){
  document.documentElement.lang=locale
  if(locale!=='en')return
  for(const el of document.querySelectorAll('[data-en]')){
    const caption=Array.from(el.childNodes).find(n=>n.nodeType===Node.TEXT_NODE&&n.data.trim())
    caption.data=el.dataset.en
  }
  for(const name of ['aria-label','title','placeholder']){
    for(const el of document.querySelectorAll('[data-en-'+name+']')){
      el.setAttribute(name,el.getAttribute('data-en-'+name))
    }
  }
}
