import asyncio,glob
from playwright.async_api import async_playwright
from pathlib import Path
PAGE=(Path(__file__).resolve().parent.parent/'phone/assets/remote.html').as_uri()
F="window.LOG=[];window.Native=new Proxy({hasGyro:()=>true},{get:(t,k)=>t[k]||((...a)=>{LOG.push([k,...a]);if(k=='scan')setTimeout(()=>onFound([['ID1','RISHIK-PC','192.168.1.20']]),50)})});"
async def main():
  async with async_playwright() as p:
    try:b=await p.chromium.launch()
    except Exception:
      b=await p.chromium.launch(executable_path=(glob.glob('/opt/**/chrome',recursive=True)+glob.glob('/root/.cache/ms-playwright/**/chrome',recursive=True))[0])
    for w,h in ((393,780),(360,600)):
      c=await b.new_context(viewport={'width':w,'height':h},has_touch=True,device_scale_factor=1.5)
      g=await c.new_page(); g.on('pageerror',lambda e:print('ERR',e)); await g.add_init_script(F)
      await g.goto(PAGE)
      on="onInfo(['RISHIK-PC','0','3840,1080','1920,1080','1920,1080']);onStatus('connected')"
      await g.evaluate("onStatus('unpaired')"); await g.wait_for_timeout(150); await g.screenshot(path=f'/tmp/u{w}_0.png')
      await g.fill('#code','abcd 2345'); await g.click('#go'); await g.evaluate(on)
      await g.wait_for_timeout(100); await g.evaluate("document.querySelector('#toast').textContent=''"); await g.screenshot(path=f'/tmp/u{w}_1.png')
      await g.click('[data-mode=touch]'); await g.screenshot(path=f'/tmp/u{w}_2.png'); await g.click('[data-mode=point]')
      await g.click('#set'); await g.screenshot(path=f'/tmp/u{w}_3.png'); await g.click('#settings [data-close]')
      await g.evaluate("LOG.length=0"); await g.click('#ok'); await g.click('#back'); print(await g.evaluate('JSON.stringify(LOG)'))
      await g.evaluate("LOG.length=0;onField(1)"); await g.wait_for_timeout(120)
      await g.keyboard.type('teh '); await g.keyboard.press('Backspace');
      await g.evaluate("t=document.querySelector('#text');t.value=t.value.slice(0,-3)+'the 😀';t.dispatchEvent(new Event('input'))")
      for _ in range(7): await g.keyboard.press('Backspace')
      print(await g.evaluate('JSON.stringify(LOG)'))
      await g.set_viewport_size({'width':w,'height':h-300}); await g.keyboard.type('Hello'); await g.screenshot(path=f'/tmp/u{w}_4.png')
      await g.evaluate("LOG.length=0"); await g.keyboard.press('Enter'); await g.evaluate('onField(0)'); print(await g.evaluate('JSON.stringify([LOG,document.querySelector("#type").hidden])'))
    await b.close()
asyncio.run(main())
