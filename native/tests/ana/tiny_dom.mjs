// The smallest document that the studio scripts need, for tests on a machine without a browser.
// It runs the page's own script and its buttons. It has no layout, so it says nothing about how the page looks.
import {webcrypto} from 'node:crypto';

export class Node {
	constructor(name) {this.nodeName=name; this.childNodes=[]; this.parentNode=null;}
	append(...kids) {for (const kid of kids.flat()) {const node=kid instanceof Node?kid:new Text(String(kid)); node.remove(); node.parentNode=this; this.childNodes.push(node);}}
	remove() {if (this.parentNode) this.parentNode.childNodes=this.parentNode.childNodes.filter(k=>k!==this); this.parentNode=null;}
	replaceChildren(...kids) {for (const kid of [...this.childNodes]) kid.remove(); this.append(...kids);}
	contains(node) {for (let at=node;at;at=at.parentNode) if (at===this) return true; return false;}
	get isConnected() {let at=this; while (at.parentNode) at=at.parentNode; return at.nodeName==='#document';}
	get textContent() {return this.childNodes.map(k=>k.textContent).join('');}
	set textContent(value) {this.replaceChildren(new Text(String(value)));}
}
class Text extends Node {
	constructor(data) {super('#text'); this.data=data;}
	get textContent() {return this.data;}
}
const camel = name => name.replace(/-([a-z])/g,(_,c)=>c.toUpperCase());
// tag, .class, [name], [name="value"], and descendants separated by a space
function matches(node,part) {
	const [, tag, rest] = /^([a-z0-9]*)(.*)$/i.exec(part);
	if (tag && node.tagName!==tag.toUpperCase()) return false;
	return [...rest.matchAll(/\.([\w-]+)|\[([\w-]+)(?:="((?:[^"\\]|\\.)*)")?\]/g)].every(([,cls,name,value])=>cls?node.classes().includes(cls):
		value===undefined?node.attributes.has(name):node.getAttribute(name)===value.replace(/\\(.)/g,'$1'));
}
export class Element extends Node {
	constructor(name,owner) {super(name.toUpperCase()); this.ownerDocument=owner; this.attributes=new Map(); this.listeners={}; this.typed=null; this.open=false;}
	get tagName() {return this.nodeName;}
	classes() {return (this.getAttribute('class')||'').split(/\s+/);}
	setAttribute(name,value) {this.attributes.set(name,String(value)); if (name==='open') this.open=true;}
	getAttribute(name) {return this.attributes.has(name)?this.attributes.get(name):null;}
	get dataset() {return Object.fromEntries([...this.attributes].filter(([k])=>k.startsWith('data-')).map(([k,v])=>[camel(k.slice(5)),v]));}
	get value() {
		if (this.typed!==null) return this.typed;
		if (this.tagName!=='SELECT') return this.getAttribute('value')||'';
		const options = this.querySelectorAll('option');
		return (options.find(o=>o.attributes.has('selected'))||options[0])?.getAttribute('value')||'';
	}
	set value(next) {this.typed=String(next);}
	get type() {return this.getAttribute('type')||'text';}
	get disabled() {return this.attributes.has('disabled');}
	set disabled(value) {value?this.attributes.set('disabled',''):this.attributes.delete('disabled');}
	addEventListener(name,run) {(this.listeners[name]??=[]).push(run);}
	dispatch(name,event={}) {this['on'+name]?.(event); for (const run of this.listeners[name]||[]) run(event);}
	click() {if (this.tagName==='SUMMARY') {this.parentNode.open=!this.parentNode.open; this.parentNode.dispatch('toggle');} else if (!this.disabled) this.dispatch('click',{target:this});}
	focus() {this.ownerDocument.activeElement=this;}
	setSelectionRange() {}
	scrollIntoView() {}
	showModal() {this.open=true;}
	close() {this.open=false;}
	closest(selector) {for (let at=this;at instanceof Element;at=at.parentNode) if (matches(at,selector)) return at; return null;}
	querySelectorAll(selector) {
		const parts = selector.trim().split(/ (?![^[]*\])/);
		let found = [this];
		for (const part of parts) {
			const next = new Set();
			const walk = node=>{for (const kid of node.childNodes) if (kid instanceof Element) {if (matches(kid,part)) next.add(kid); walk(kid);}};
			found.forEach(walk);
			found = [...next];
		}
		return found;
	}
	querySelector(selector) {return this.querySelectorAll(selector)[0]||null;}
}
const storage = () => {
	const kept = new Map();
	return {getItem:k=>kept.has(k)?kept.get(k):null,setItem:(k,v)=>{kept.set(k,String(v));},removeItem:k=>{kept.delete(k);}};
};

// base: the test host. hash: the part of the address after '#', with the sign. Returns the globals for the page's script and the document to look at.
export function openPage(base,hash='') {
	const document = new Element('#document',null);
	document.nodeName = '#document';
	Object.assign(document,{activeElement:null,hidden:false,createElement:name=>new Element(name,document),createElementNS:(_,name)=>new Element(name,document),createTextNode:data=>new Text(data),
		getElementById:id=>document.querySelector('[id="'+id+'"]')});
	const main = document.createElement('main');
	main.setAttribute('id','studio');
	document.append(main,document.createElement('dialog'));
	const timers = [];
	const window = {scrollTo() {},addEventListener() {}};
	const location = {pathname:'/ana/workflows',search:'',hash};
	const history = {replaceState(_,__,to) {location.hash=to.includes('#')?to.slice(to.indexOf('#')):'';}};
	const globals = {document,window,location,history,Node,console,URL,Blob,TextDecoder,TextEncoder,structuredClone,crypto:webcrypto,setTimeout,clearTimeout,CSS:{escape:v=>v.replace(/["\\]/g,'\\$&')},
		sessionStorage:storage(),localStorage:storage(),navigator:{locks:{request:(_,run)=>run()}},matchMedia:()=>({matches:false,addEventListener() {}}),
		fetch:(path,options={})=>fetch(base+path,{...options,headers:{...options.headers,'sec-fetch-site':'same-origin'}}),setInterval:run=>{timers.push(run); return timers.length;}};
	return {globals,document,location,tick:()=>Promise.all(timers.map(run=>run()))};
}
