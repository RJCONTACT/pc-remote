import asyncio,glob,sys
from playwright.async_api import async_playwright
from pathlib import Path
PAGE=(Path(__file__).resolve().parent.parent/'phone/assets/remote.html').as_uri()
F="window.LOG=[];window.Native=new Proxy({hasGyro:()=>true},{get:(t,k)=>t[k]||((...a)=>{LOG.push([k,...a]);if(k=='scan')setTimeout(()=>onFound([['ID1','RISHIK-PC','192.168.1.20'],['ID2','LAPTOP','192.168.1.21']]),30)})});"
CHK=r"""()=>{const out=[];const vis=e=>{const r=e.getBoundingClientRect();return r.width&&r.height&&getComputedStyle(e).visibility!='hidden'};
 const sheet=[...document.querySelectorAll('.sheet')].find(s=>!s.hidden)||document;
 for(const e of sheet.querySelectorAll('button,input,textarea')){if(!vis(e))continue;const r=e.getBoundingClientRect(),n=e.id||e.ariaLabel||e.textContent;
  if(e.type!='checkbox'&&e.type!='range'&&(r.width<47.5||r.height<47.5))out.push('small '+n+' '+Math.round(r.width)+'x'+Math.round(r.height));
  if(sheet===document&&!e.closest('#keys')&&(r.right>innerWidth+1||r.bottom>innerHeight+1))out.push('offscreen '+n);
  if(e.scrollWidth>e.clientWidth+1&&e.tagName=='BUTTON'&&e.id!='who')out.push('clipped '+n)}
 for(const e of sheet.querySelectorAll('*'))if(vis(e)&&[...e.childNodes].some(n=>n.nodeType==3&&n.data.trim())&&parseFloat(getComputedStyle(e).fontSize)<14)out.push('tiny '+e.textContent.slice(0,20));return out}"""
async def main():
  async with async_playwright() as p:
    try:b=await p.chromium.launch()
    except Exception:b=await p.chromium.launch(executable_path=(glob.glob('/opt/**/chrome',recursive=True)+glob.glob('/root/.cache/ms-playwright/**/chrome',recursive=True))[0])
    for w,h,z in ((393,780,1),(360,600,1),(393,780,1.3),(360,640,1.3)):
      c=await b.new_context(viewport={'width':w,'height':h},has_touch=True,device_scale_factor=1.5)
      g=await c.new_page(); g.on('pageerror',lambda e:print('ERR',e)); await g.add_init_script(F)
      await g.goto(PAGE); await g.add_script_tag(path='/tmp/axe/node_modules/axe-core/axe.min.js')
      if z!=1: await g.evaluate("z=>{const l=[...document.querySelectorAll('*')].map(e=>[e,parseFloat(getComputedStyle(e).fontSize)]);l.forEach(([e,f])=>e.style.fontSize=f*z+'px')}",z)
      async def look(n):
        await g.wait_for_timeout(80)
        r=await g.evaluate("async()=>(await axe.run(document,{resultTypes:['violations']})).violations.map(v=>v.id+': '+v.nodes.map(n=>n.target+' '+(n.any[0]?.data?.contrastRatio||'')).slice(0,4).join(' | '))") if z==1 and w==393 else []
        q=await g.evaluate(CHK); print(w,h,z,n,'OK' if not r and not q else r+q)
        await g.screenshot(path=f'/tmp/x{w}_{z}_{n}.png')
      await g.evaluate("onStatus('unpaired')"); await look('pair')
      await g.click('#pcs button'); await g.fill('#code','AB'); await g.click('#go'); await look('pairerr')
      await g.evaluate("onInfo(['RISHIK-PC','0','3840,1080','1920,1080','1920,1080']);onStatus('connected');toast('')"); await look('point')
      await g.click('[data-mode=touch]'); await look('touch'); await g.click('[data-mode=dpad]')
      await g.click('#set'); await look('settings'); await g.click('#settings [data-close]')
      await g.click('#pwr'); await look('power'); await g.click('#power [data-close]')
      await g.evaluate("LOG.length=0;for(const s of ['#ok','#back','[data-mouse=\"1\"]','[data-key=\"11\"]','#scroll button'])document.querySelector(s)?.click()"); await g.wait_for_timeout(30)
      print('  screen-reader click:',await g.evaluate('JSON.stringify(LOG)'))
      await g.click('#kb'); await look('type')
    await b.close()
asyncio.run(main())
