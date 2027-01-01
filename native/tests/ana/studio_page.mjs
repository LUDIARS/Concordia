// 配られたワークフローの画面を、ブラウザーなしで開いて押す。control_view.mjs と workflow_list.mjs が使う。
import {mkdtemp,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {openPage} from './tiny_dom.mjs';

export async function openStudio(base,hash='') {
	const html = await (await fetch(base+'/ana/workflows')).text();
	const page = openPage(base,hash);
	const script = html.slice(html.indexOf('>',html.lastIndexOf('<script'))+1,html.lastIndexOf('</script>'));
	//配られた画面のスクリプトを、そのまま 1 つのファイルにして読み込む。画面の部品 (document など) は引数で渡す
	const folder = await mkdtemp(join(tmpdir(),'studio-page-'));
	try {
		const file = join(folder,'page.mjs');
		await writeFile(file,'export default function ('+Object.keys(page.globals).join(',')+') {\n'+script+'\n}\n');
		(await import(pathToFileURL(file).href)).default(...Object.values(page.globals));
	} finally {
		await rm(folder,{recursive:true});
	}
	const button = (name,within=page.document) => within.querySelectorAll('button').find(b=>b.textContent===name);
	const until = async (look,what,ms=5000)=>{
		for (const end=Date.now()+ms;Date.now()<end;await new Promise(r=>setTimeout(r,25))) {const found = look(); if (found) return found;}
		throw new Error('画面に出ない: '+what+'\n'+page.document.textContent.slice(0,2000));
	};
	const press = async (name,within) => (await until(()=>button(name,within),name)).click();
	return {...page,html,button,until,press,text:()=>page.document.getElementById('studio').textContent,dialog:page.document.querySelector('dialog'),
		async enter() {
			await press('本人の確認');
			page.document.querySelector('[aria-label="管理トークン"]').value = 'test-token';
			await press('確認する');
			await until(()=>page.document.getElementById('studio').textContent.includes('本人と確かめられています'),'本人の確認の結果');
		}};
}
