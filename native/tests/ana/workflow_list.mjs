// ワークフロー一覧: 配る「Officina更新の記事」を画面から取り込み、偽の dots が書き、人が画面で読んで決めるまで。
// エンジン・連合の台帳・画面のスクリプトは本物。dots の Nexus は決めた返事を返すだけ。ブラウザーは使わないので、見た目 (幅・折り返し) は確かめない。
// 使い方: node native/tests/ana/workflow_list.mjs <concordia_ana_studio_test_host>
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import {startHost} from './control_view_host.mjs';
import {openStudio} from './studio_page.mjs';

const sheet = readFileSync(new URL('../../examples/workflows/officina-article.json',import.meta.url));
const name = '記事/Officina更新の記事';

test('ワークフロー一覧',{timeout:120_000},async t=>{
	const world = await startHost(process.argv[2]);
	try {
		const page = await openStudio(world.base);
		await page.enter();
		const field = (label,within=page.document) => page.until(()=>within.querySelectorAll('[aria-label]').find(n=>n.getAttribute('aria-label').startsWith(label)),label);
		const card = () => page.document.querySelectorAll('.entry').find(c=>c.textContent.includes(name));
		const row = () => page.document.querySelectorAll('.run').find(r=>r.textContent.includes('1月の記事'));
		// 画面は自分で読み直す。試験では、その回を手で進める
		const wait = async (look,what) => {for (let i=0;i<120;++i) {const found = look(); if (found) return found; await page.tick(); await new Promise(r=>setTimeout(r,250));} throw new Error('画面に出ない: '+what+'\n'+page.text().slice(0,2000));};

		await t.test('配る定義を取り込み、文を見て、動かせる版にする',async ()=>{
			await page.press('シートを取込');
			const file = await field('定義シート',page.dialog);
			file.files = [new Blob([sheet])];
			await file.onchange();
			await page.press('親で検査して編集',page.dialog);
			await page.until(()=>page.text().includes('今の接続で動かせる'),'検査の結果');
			page.document.querySelectorAll('.card')[1].click();
			assert.match((await field('頼みの文')).textContent || (await field('頼みの文')).value,/^Officina更新の記事の材料を集める/);
			assert.ok(page.text().includes('頼む相手'));
			await page.press('保存');
			await page.press('保存して動かせるようにする',page.dialog);
			await page.until(()=>card()?.textContent.includes('動かせる ・ v1'),'動かせる版');
		});

		await t.test('一覧に、だれが何をするかと、まだ動かしていないことが出る',()=>{
			const steps = card().querySelectorAll('.outline li').map(li=>li.textContent);
			assert.deepEqual(steps.slice(0,4),['01dots が Officina の更新を集めるdots','02dots が記事を書くdots','03人が記事を読んで決めるreviewer が決める','04人が AIノートに置いて公開するreviewer が決める']);
			assert.match(card().textContent,/まだ動かしていません/);
			// 設定ファイルの物は読むだけで下に並ぶ。画面で作った物を、もう一度そこに出さない
			const kept = page.document.querySelectorAll('.list li').map(li=>li.textContent).filter(s=>s.includes('人が始める'));
			assert.ok(kept.some(s=>s.includes('確認済みの成果物を登録し')) && !kept.some(s=>s.includes('Officina更新の記事')));
			assert.equal(page.location.hash,'#list');
		});

		await t.test('始めると dots が 2 つの仕事を返し、人の答えを待つ',async ()=>{
			await page.press('始める',card());
			const since = await field('since',page.dialog);
			since.value = 'a'.repeat(40);
			since.dispatch('input',{target:since});
			const title = await field('この実行の名前',page.dialog);
			title.value = '1月の記事';
			title.dispatch('input',{target:title});
			await page.press('1件を始める',page.dialog);
			await wait(()=>row()?.querySelector('.confirm'),'人の判断');
			assert.match(row().querySelector('.confirm').textContent,/この記事を載せてよい/);
			assert.match(page.location.hash,/^#run=/);
		});

		await t.test('決める前に返事を読める。文は文のまま出す',async ()=>{
			await page.press('返事を読む',row().querySelector('.confirm'));
			await page.until(()=>page.dialog.textContent.includes('正しさは確かめていません'),'返事');
			assert.ok(page.dialog.textContent.includes('<b>太字にはならない</b>'));
			assert.equal(page.dialog.querySelectorAll('.words b').length+page.dialog.querySelectorAll('.words a').length,0);
			await page.press('閉じる',page.dialog);
		});

		await t.test('一覧に答え待ちが出て、1 回でその実行へ行ける',async ()=>{
			const address = page.location.hash;
			await page.press('ワークフロー一覧');
			assert.match(card().textContent,/答え待ち 1 件/);
			await page.press('実行を見る',card());
			await page.until(()=>row()?.querySelector('.confirm'),'開いた実行');
			assert.equal(page.location.hash,address);
			// 同じ所を、外から開ける。本人の確認の前は、返事を読ませない
			const other = await openStudio(world.base,address);
			const seen = await other.until(()=>other.document.querySelector('.run .confirm'),'外から開いた実行');
			assert.equal(other.button('許可',seen),undefined);
			await other.press('返事を読む',seen);
			assert.match(other.dialog.textContent,/本人の確認/);
		});

		await t.test('許し、公開したと答えると終わる',async ()=>{
			await page.press('許可',row().querySelector('.confirm'));
			const place = await wait(()=>row()?.querySelectorAll('.confirm').find(c=>c.textContent.includes('AIノートに置いて公開した')),'公開の確かめ');
			await page.press('許可',place);
			await wait(()=>row()?.querySelector('.runHeader').textContent.includes('完了'),'完了');
			await page.press('ワークフロー一覧');
			assert.match(card().textContent,/前回完了1月の記事/);
			assert.doesNotMatch(card().textContent,/答え待ち/);
		});
	} finally {
		await world.stop();
	}
});
