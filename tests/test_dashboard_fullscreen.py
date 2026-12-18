"""Browser fullscreen lifecycle without board requests or real hardware."""
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DashboardFullscreenTests(unittest.TestCase):
    def test_activation_exit_and_pending_navigation(self):
        page = (ROOT / 'web/index.html').read_text()
        source = page[page.index("const fullscreenToggle ="):page.index('let screenLock =')]
        harness = r'''
const assert=require('node:assert/strict');
const navigator={userAgent:'Mozilla/5.0 (Linux; Android 14) Chrome/131'};
const button={hidden:true,setAttribute(k,v){this[k]=v;}};
const guide={open:false,shows:0,showModal(){this.open=true;this.shows++;},close(){this.open=false;}};
const elements={'fullscreen-toggle':button,'fullscreen-guide':guide,'fullscreen-guide-close':{}};
const $=id=>elements[id];
const standalone=new EventTarget();standalone.matches=false;
const window={matchMedia:()=>standalone};
let activation=false,requests=0,exits=0,options,resolvePending;
const root={async requestFullscreen(opts){
 requests++;options=opts;
 if(!activation)throw Error('user activation required');
 if(resolvePending===null)await new Promise(resolve=>resolvePending=resolve);
 document.fullscreenElement=root;document.dispatchEvent(new Event('fullscreenchange'));
}};
const document=Object.assign(new EventTarget(),{documentElement:root,fullscreenEnabled:true,
 fullscreenElement:null,async exitFullscreen(){
  exits++;document.fullscreenElement=null;document.dispatchEvent(new Event('fullscreenchange'));
 }});
const flush=()=>new Promise(resolve=>setImmediate(resolve));
const tap=(control=false)=>({isTrusted:true,target:{closest:()=>control?{}:null}});
'''
        cases = r'''
(async()=>{
 syncDashboardFullscreen(false);assert(button.hidden);assert.equal(requests,0);
 syncDashboardFullscreen(true);await flush();
 assert.equal(requests,1);assert(!button.hidden);assert.equal(button.textContent,'全屏');
 for(let n=0;n<5;n++)syncDashboardFullscreen(true);
 assert.equal(requests,1); // A rejected request must not become a retry loop.
 activation=true;
 dashboardFullscreenGesture(tap(true));assert.equal(requests,1);
 dashboardFullscreenGesture({...tap(),isTrusted:false});assert.equal(requests,1);
 dashboardFullscreenGesture(tap());await flush();
 assert.equal(requests,2);assert.equal(options.navigationUI,'hide');
 assert.equal(document.fullscreenElement,root);assert.equal(button.textContent,'退出全屏');
 // Browser Back must stay exited for the current landscape session.
 await document.exitFullscreen();dashboardFullscreenGesture(tap());await flush();
 assert.equal(requests,2);assert.equal(document.fullscreenElement,null);
 // The explicit fullscreen button still works after manual dismissal.
 button.onclick();await flush();assert.equal(document.fullscreenElement,root);
 button.onclick();await flush();assert.equal(document.fullscreenElement,null);
 dashboardFullscreenGesture(tap());assert.equal(requests,3);
 // A new landscape session can enter automatically after activation.
 syncDashboardFullscreen(false);syncDashboardFullscreen(true);await flush();
 assert.equal(document.fullscreenElement,root);
 syncDashboardFullscreen(false);await flush();assert(button.hidden);
 assert.equal(document.fullscreenElement,null);
 // A request completing after navigation/backgrounding is immediately released.
 resolvePending=null;syncDashboardFullscreen(true);
 assert(fullscreenPending);const count=requests;
 dashboardFullscreenGesture(tap());assert.equal(requests,count);
 syncDashboardFullscreen(false);resolvePending();await flush();
 assert.equal(document.fullscreenElement,null);assert(!fullscreenOwned);assert(button.hidden);
 // Never exit a fullscreen element entered by another component.
 document.fullscreenElement={};const before=exits;
 syncDashboardFullscreen(true);syncDashboardFullscreen(false);
 assert.equal(exits,before);
 console.log('Android fullscreen activation, lifecycle, exit and race checks passed');
})().catch(e=>{console.error(e);process.exitCode=1;});
'''
        subprocess.run(['node', '-e', harness + source + cases], check=True)
        for ua in ['Mozilla/5.0 (Macintosh)']:
            non_android = harness.replace("Mozilla/5.0 (Linux; Android 14) Chrome/131", ua)
            subprocess.run(['node', '-e', non_android + source +
                            'syncDashboardFullscreen(true);assert(button.hidden);assert.equal(requests,0);'],
                           check=True)

        iphone = harness.replace('Mozilla/5.0 (Linux; Android 14) Chrome/131', 'iPhone Safari/605.1.15')
        iphone += '\nroot.requestFullscreen=undefined;document.fullscreenEnabled=false;\n'
        iphone_cases = r'''
(async()=>{
 syncDashboardFullscreen(true);await flush();
 assert.equal(requests,0);assert(!button.hidden);assert.equal(button.textContent,'全屏指南');
 dashboardFullscreenGesture(tap());assert.equal(guide.shows,0);assert.equal(requests,0);
 button.onclick();assert(guide.open);assert.equal(guide.shows,1);
 elements['fullscreen-guide-close'].onclick();assert(!guide.open);
 button.onclick();syncDashboardFullscreen(false);assert(!guide.open&&button.hidden);
 syncDashboardFullscreen(true);button.onclick();assert(guide.open);
 navigator.standalone=true;fullscreenIndicator();assert(button.hidden&&!guide.open);
 assert.equal(requests,0); // iOS standalone must not request native fullscreen.
 navigator.standalone=false;standalone.matches=true;standalone.dispatchEvent(new Event('change'));
 assert(button.hidden);syncDashboardFullscreen(false);syncDashboardFullscreen(true);
 assert(button.hidden);assert.equal(requests,0);
 standalone.matches=false;standalone.dispatchEvent(new Event('change'));
 assert(!button.hidden);button.onclick();assert(guide.open);
 console.log('iPhone Safari tab, guide, dismissal and home-screen display checks passed');
})().catch(e=>{console.error(e);process.exitCode=1;});
'''
        subprocess.run(['node', '-e', iphone + source + iphone_cases], check=True)
        self.assertIn('name="apple-mobile-web-app-capable" content="yes"', page)
        self.assertIn('name="apple-mobile-web-app-status-bar-style" content="black-translucent"', page)


if __name__ == '__main__':
    unittest.main()
