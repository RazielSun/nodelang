// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// NodeLang graph view: draws the placed graph the extension posts (layout happened there). Pan with drag, zoom with
// the wheel, click a box or an edge to reveal its line. All text goes through textContent (never innerHTML).
(function () {
	const vscode = acquireVsCodeApi();
	const svgNs = 'http://www.w3.org/2000/svg';
	const canvas = document.getElementById('canvas');
	const world = document.getElementById('world');
	const banner = document.getElementById('banner');
	const title = document.getElementById('title');
	const status = document.getElementById('status');
	const readsBox = document.getElementById('reads');
	const rawBox = document.getElementById('raw');
	const side = document.getElementById('side');
	const sideToggle = document.getElementById('sideToggle');
	/** The provider's side panel (null: none); shown unless the user hid it. */
	let sidePanel = null;
	let sideHidden = false;
	const sideSections = new Map();

	function drawSide(panel) {
		sidePanel = panel;
		sideSections.clear();
		side.replaceChildren();
		sideToggle.hidden = !panel;
		if (!panel) { side.hidden = true; return; }
		sideToggle.textContent = panel.title;
		side.hidden = sideHidden;
		for (const section of panel.sections) {
			const box = document.createElement('div');
			box.className = 'section';
			const head = document.createElement('div');
			head.className = 'section-title';
			head.textContent = section.title;
			if (section.note) {
				const note = document.createElement('span');
				note.className = 'section-note';
				note.textContent = section.note;
				head.appendChild(note);
			}
			head.addEventListener('click', () => reveal(section.line));
			box.appendChild(head);
			for (const item of section.items) {
				const row = document.createElement('div');
				row.className = `item ${item.kind || 'item'}`;
				row.textContent = item.text;
				row.addEventListener('click', () => reveal(item.line));
				box.appendChild(row);
			}
			side.appendChild(box);
			if (section.node) sideSections.set(section.node, box);
		}
	}

	sideToggle.addEventListener('click', () => {
		sideHidden = !sideHidden;
		side.hidden = sideHidden || !sidePanel;
		fit();
	});

	/** The cursor's node (or the node it sits in) marks and scrolls to its section. */
	function sideFollow(id) {
		let current = null;
		for (const [node, box] of sideSections) {
			const on = !!id && (id === node || id.startsWith(node + '/'));
			box.classList.toggle('current', on);
			if (on) current = box;
		}
		if (current) current.scrollIntoView({ block: 'nearest' });
	}
	const readCount = document.getElementById('readCount');
	const m = { titleHeight: 22, typeHeight: 16, rowHeight: 15, padX: 10, blockHeader: 28 };

	let view = { x: 0, y: 0, k: 1 };
	let graph = null;
	/** The file the current view was fitted to: a new file is fitted again, an edit of the same file keeps pan / zoom. */
	let fittedTo = null;
	const boxes = new Map();

	function el(name, attrs, parent) {
		const node = document.createElementNS(svgNs, name);
		for (const key in attrs) node.setAttribute(key, String(attrs[key]));
		if (parent) parent.appendChild(node);
		return node;
	}

	function text(parent, x, y, value, cls) {
		const node = el('text', { x, y, class: cls }, parent);
		node.textContent = value;
		return node;
	}

	function apply() {
		world.setAttribute('transform', `translate(${view.x},${view.y}) scale(${view.k})`);
	}

	function fit() {
		if (!graph) return;
		const w = canvas.clientWidth || 800;
		const h = canvas.clientHeight || 600;
		const k = Math.min(w / (graph.width + 40), h / (graph.height + 40), 1.5);
		view = { k, x: (w - graph.width * k) / 2, y: (h - graph.height * k) / 2 };
		apply();
	}

	function reveal(line) {
		if (line > 0) vscode.postMessage({ type: 'reveal', line });
	}

	function draw(next) {
		graph = next;
		boxes.clear();
		world.textContent = '';
		const containers = el('g', { class: 'containers' }, world);
		const edgeLayer = el('g', { class: 'edges' }, world);
		const nodeLayer = el('g', { class: 'nodes' }, world);

		for (const node of graph.nodes) {
			if (!node.container) continue;
			const g = el('g', { class: `block depth${Math.min(node.depth, 3)}${styleClass(node)}` }, containers);
			el('rect', { x: node.x, y: node.y, width: node.width, height: node.height, rx: 6 }, g);
			foldToggle(g, node);
			const head = text(g, node.x + m.padX + 14, node.y + 18, node.label, 'block-title');
			if (node.type) text(g, node.x + m.padX + 14 + node.label.length * 7.8 + 8, node.y + 18, node.type, 'block-type');
			node.rows.forEach((row, i) => text(g, node.x + m.padX, node.y + m.blockHeader + 4 + i * m.rowHeight, row, 'row'));
			head.addEventListener('click', () => reveal(node.line));
			g.addEventListener('dblclick', (event) => { event.stopPropagation(); reveal(node.line); });
			boxes.set(node.id, g);
		}

		for (const edge of graph.edges) {
			if (edge.points.length < 2) continue;
			const g = el('g', { class: `edge kind-${edge.kind}` }, edgeLayer);
			const d = edge.curve ? curvePath(edge.points) : edge.points.map((p, i) => `${i ? 'L' : 'M'}${p.x},${p.y}`).join(' ');
			el('path', { d, class: 'hit' }, g);
			el('path', { d, class: 'line', 'marker-end': 'url(#arrow)' }, g);
			if (edge.label && edge.labelAt) {
				const size = edge.labelSize || { width: edge.label.length * 6.6 + 6, height: 15 };
				el('rect', { x: edge.labelAt.x, y: edge.labelAt.y, width: size.width, height: size.height, rx: 2, class: 'edge-label-bg' }, g);
				const label = text(g, edge.labelAt.x + 3, edge.labelAt.y + 11, edge.labelText || edge.label, 'edge-label');
				// The layout reserved the band before the font was known, and a zoomed-out view rounds letter widths up: fix
				// the drawn width, never wider than the band.
				label.setAttribute('textLength', Math.min(label.getBBox().width, size.width - 6));
				label.setAttribute('lengthAdjust', 'spacingAndGlyphs');
			}
			const tip = el('title', {}, g);
			tip.textContent = `${edge.source} → ${edge.target}${edge.detail || edge.label ? '\n' + (edge.detail || edge.label) : ''}\nline ${edge.line}`;
			g.addEventListener('click', () => reveal(edge.line));
		}

		for (const node of graph.nodes) {
			if (node.container) continue;
			const g = el('g', { class: `box kind-${node.kind}${node.folded ? ' folded' : ''}${styleClass(node)}` }, nodeLayer);
			el('rect', { x: node.x, y: node.y, width: node.width, height: node.height, rx: node.style && node.style.shape === 'state' ? 12 : 4 }, g);
			if (node.foldable) foldToggle(g, node);
			text(g, node.x + m.padX + (node.foldable ? 14 : 0), node.y + 15, node.label, 'title');
			let y = node.y + m.titleHeight;
			if (node.type) { text(g, node.x + m.padX, y + 9, node.type, 'type'); y += m.typeHeight; }
			node.rows.forEach((row, i) => text(g, node.x + m.padX, y + 9 + i * m.rowHeight, row, 'row'));
			const tip = el('title', {}, g);
			tip.textContent = `${node.label}${node.type ? ' = ' + node.type : ''}${node.line ? '  · line ' + node.line : ''}`;
			g.addEventListener('click', () => reveal(node.line));
			boxes.set(node.id, g);
		}
		if (fittedTo !== graph.title) { fit(); fittedTo = graph.title; }
	}

	/** A dialect profile's look: `color-<chart colour>` and `shape-<shape>` classes (graph.css). */
	function styleClass(node) {
		const style = node.style || {};
		return (/^[a-z]+$/.test(style.color || '') ? ` color-${style.color}` : '') + (style.shape === 'state' ? ' shape-state' : '');
	}

	/** ELK spline route: a start point, then cubic Bézier control triples. */
	function curvePath(points) {
		let d = `M${points[0].x},${points[0].y}`;
		for (let i = 1; i + 2 < points.length; i += 3) d += ` C${points[i].x},${points[i].y} ${points[i + 1].x},${points[i + 1].y} ${points[i + 2].x},${points[i + 2].y}`;
		return d;
	}

	/** ▸ folded / ▾ open; a click asks the extension to lay the graph out again. */
	function foldToggle(parent, node) {
		const toggle = text(parent, node.x + m.padX - 2, node.y + (node.container ? 18 : 15), node.folded ? '▸' : '▾', 'fold');
		toggle.addEventListener('click', (event) => {
			event.stopPropagation();
			vscode.postMessage({ type: 'fold', id: node.id });
		});
	}

	function showErrors(errors, stale) {
		if (!errors || errors.length === 0) { banner.hidden = true; return; }
		banner.hidden = false;
		const first = errors[0];
		banner.textContent = `${stale ? 'Showing the last good graph. ' : ''}Line ${first.line}: ${first.message}${errors.length > 1 ? ` (+${errors.length - 1} more)` : ''}`;
		banner.onclick = () => reveal(first.line);
	}

	function overlapPairs() {
		const labels = [...world.querySelectorAll('.edge-label')];
		// Width from the real font (getBBox); height from the label's band, because getBBox's height is the font's line
		// box (ascent + descent of every fallback face), not the glyphs.
		const rects = labels.map((t) => {
			const text = t.getBBox();
			const band = t.previousElementSibling.getBBox();
			return { x: text.x, width: text.width, y: band.y, height: band.height };
		});
		const pairs = [];
		for (let i = 0; i < rects.length; i++) {
			for (let j = i + 1; j < rects.length; j++) {
				const a = rects[i], b = rects[j];
				if (a.x < b.x + b.width - 0.5 && b.x < a.x + a.width - 0.5 && a.y < b.y + b.height - 0.5 && b.y < a.y + a.height - 0.5) {
					pairs.push(`${labels[i].textContent} @${Math.round(a.x)},${Math.round(a.y)} / ${labels[j].textContent} @${Math.round(b.x)},${Math.round(b.y)}`);
				}
			}
		}
		return pairs;
	}


	/** What is on screen, counted from the DOM: the extension keeps the last report (its tests read it). */
	function report() {
		const current = [...boxes].find(([, g]) => g.classList.contains('current'));
		vscode.postMessage({
			type: 'rendered',
			title: title.textContent,
			boxes: world.querySelectorAll('.box').length,
			blocks: world.querySelectorAll('.block').length,
			edges: world.querySelectorAll('.edge').length,
			labels: [...world.querySelectorAll('.box .title, .block .block-title')].map((t) => t.textContent),
			banner: banner.hidden ? '' : banner.textContent,
			current: current ? current[0] : null,
			scale: view.k,
			// Drawn edge labels whose real boxes (the font VS Code actually uses) intersect.
			side: side.hidden ? null : { sections: side.querySelectorAll('.section').length, items: side.querySelectorAll('.item').length, current: (side.querySelector('.section.current .section-title') || {}).firstChild ? side.querySelector('.section.current .section-title').firstChild.textContent : null },
			labelOverlaps: overlapPairs().length,
			overlapping: overlapPairs().slice(0, 5),
			// Labels whose drawn text is wider than the band reserved for it in the layout. The text's advance, not getBBox:
			// zoomed far out, getBBox is up to a screen pixel (many graph units) too wide.
			labelsTooWide: [...world.querySelectorAll('.edge-label')].filter((t) => t.getComputedTextLength() > t.previousElementSibling.getBBox().width + 0.5).map((t) => t.textContent).slice(0, 5),
			// How much of the canvas the graph fills along its tighter axis (1 = fitted edge to edge).
			coverage: graph ? Math.max((graph.width * view.k) / Math.max(1, canvas.clientWidth), (graph.height * view.k) / Math.max(1, canvas.clientHeight)) : 0,
		});
	}

	window.addEventListener('message', (event) => {
		const message = event.data;
		if (message.type === 'testFit') { fit(); return; }
		if (message.type === 'testClick') {
			// A real DOM click on the box, through the same listener a mouse click reaches.
			const g = boxes.get(message.id);
			if (g) g.dispatchEvent(new MouseEvent('click', { bubbles: true }));
			return;
		}
		if (message.type === 'graph') {
			title.textContent = message.graph.title;
			status.textContent = `${message.graph.nodes.length} nodes · ${message.graph.edges.length} edges`;
			if (typeof message.reads === 'boolean') readsBox.checked = message.reads;
			if (typeof message.profiled === 'boolean') {
				document.getElementById('rawLabel').hidden = !message.profiled;
				document.getElementById('dialect').textContent = message.dialect ? `(${message.dialect})` : '';
				rawBox.checked = message.raw === true;
			}
			if (typeof message.readCount === 'number') readCount.textContent = `(${message.readCount})`;
			if (typeof message.editable === 'boolean') editable = message.editable;
			if (message.panel !== undefined && !message.stale) drawSide(message.panel);
			if (!message.stale || !graph) draw(message.graph);
			showErrors(message.errors, message.stale);
		} else if (message.type === 'busy') {
			status.textContent = message.message;
		} else if (message.type === 'error') {
			banner.hidden = false;
			banner.textContent = message.message;
			banner.onclick = null;
		} else if (message.type === 'highlight') {
			for (const [id, g] of boxes) g.classList.toggle('current', id === message.id);
			sideFollow(message.id);
		}
		report();
	});

	// Pan and zoom.
	let drag = null;
	let suppressClick = false;
	/** Moves and connections are offered only for graphs the extension can edit (the generic analysis). */
	let editable = false;
	/** The box (or block) under a pointer event, with its node. */
	function boxAt(target) {
		const g = target && target.closest ? target.closest('.box, .block') : null;
		if (!g) return null;
		for (const [id, box] of boxes) if (box === g) return { id, g, node: graph.nodes.find((n) => n.id === id) };
		return null;
	}

	// Drag on empty canvas pans; drag on a box moves it (kept per user, not in the file); Shift+drag from a box to
	// another adds a transition `a -> b` to the source (same block only; the extension checks and edits the text).
	canvas.addEventListener('mousedown', (event) => {
		if (event.button !== 0 || event.target.classList.contains('fold')) return;
		const hit = editable ? boxAt(event.target) : null;
		if (hit && event.shiftKey) {
			const start = toWorld(event);
			drag = { kind: 'connect', from: hit.id, line: el('line', { x1: start.x, y1: start.y, x2: start.x, y2: start.y, class: 'connect' }, world), moved: false };
		} else if (hit) {
			drag = { kind: 'box', id: hit.id, g: hit.g, x: event.clientX, y: event.clientY, dx: 0, dy: 0, moved: false };
		} else {
			drag = { kind: 'pan', x: event.clientX - view.x, y: event.clientY - view.y, moved: false };
		}
	});
	window.addEventListener('mousemove', (event) => {
		if (!drag) return;
		drag.moved = true;
		if (drag.kind === 'pan') {
			view.x = event.clientX - drag.x;
			view.y = event.clientY - drag.y;
			apply();
		} else if (drag.kind === 'box') {
			drag.dx = (event.clientX - drag.x) / view.k;
			drag.dy = (event.clientY - drag.y) / view.k;
			drag.g.setAttribute('transform', `translate(${drag.dx},${drag.dy})`);
		} else {
			const p = toWorld(event);
			drag.line.setAttribute('x2', p.x);
			drag.line.setAttribute('y2', p.y);
		}
	});
	// mouseup comes before click: remember a drag so the click that ends it does not jump to a line.
	window.addEventListener('mouseup', (event) => {
		const done = drag;
		drag = null;
		suppressClick = !!(done && done.moved);
		if (!done || !done.moved) { if (done && done.line) done.line.remove(); return; }
		if (done.kind === 'box') vscode.postMessage({ type: 'moved', id: done.id, dx: done.dx, dy: done.dy });
		if (done.kind === 'connect') {
			done.line.remove();
			const hit = boxAt(document.elementFromPoint(event.clientX, event.clientY));
			if (hit && hit.id !== done.from) vscode.postMessage({ type: 'connect', from: done.from, to: hit.id });
		}
	});

	function toWorld(event) {
		const rect = canvas.getBoundingClientRect();
		return { x: (event.clientX - rect.left - view.x) / view.k, y: (event.clientY - rect.top - view.y) / view.k };
	}
	canvas.addEventListener('click', (event) => { if (suppressClick) { event.stopPropagation(); suppressClick = false; } }, true);
	canvas.addEventListener('wheel', (event) => {
		event.preventDefault();
		const rect = canvas.getBoundingClientRect();
		const px = event.clientX - rect.left;
		const py = event.clientY - rect.top;
		const k = Math.min(4, Math.max(0.05, view.k * Math.exp(-event.deltaY * 0.0015)));
		view.x = px - ((px - view.x) * k) / view.k;
		view.y = py - ((py - view.y) * k) / view.k;
		view.k = k;
		apply();
	}, { passive: false });
	document.getElementById('fit').addEventListener('click', fit);
	document.getElementById('resetLayout').addEventListener('click', () => vscode.postMessage({ type: 'resetLayout' }));
	readsBox.addEventListener('change', () => vscode.postMessage({ type: 'reads', on: readsBox.checked }));
	rawBox.addEventListener('change', () => vscode.postMessage({ type: 'raw', on: rawBox.checked }));
	window.addEventListener('resize', () => { if (graph && !fitted) fit(); });

	vscode.postMessage({ type: 'ready' });
})();
