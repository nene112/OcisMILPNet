'use strict';

const fs = require('fs');
const path = require('path');

const loadOnly = process.argv.includes('--load-only');
const inspectOnly = process.argv.includes('--inspect');
const addonPath = process.env.OCIS_NODE_ADDON
	|| path.join(__dirname, '..', 'build-vs2019', 'OcisMILPNet_node', 'Release', 'OcisMILPNet.node');
const addon = require(addonPath);
const handle = addon.create();
const loadCase = addon.loadCase || addon.loadSj;

if (typeof loadCase !== 'function' || typeof addon.solveSparsity !== 'function') {
	console.error('Node addon is missing required exports');
	process.exit(4);
}

if (loadOnly) {
	addon.destroy(handle);
	console.log('Node addon load: PASS');
	process.exit(0);
}

const repoRoot = path.resolve(__dirname, '..', '..', '..', '..');

function resolveCaseDir() {
	if (process.env.OCIS_CASE_DIR) return path.resolve(process.env.OCIS_CASE_DIR);
	const dash = process.argv.indexOf('--case');
	if (dash >= 0 && process.argv[dash + 1]) return path.resolve(process.argv[dash + 1]);
	const positional = process.argv.slice(2).filter(function (a) {
		return a !== '--load-only' && a !== '--inspect' && a !== '--case' && !String(a).startsWith('--');
	});
	if (positional[0]) return path.resolve(positional[0]);
	return path.join(__dirname, '..', 'data', 'sj');
}

const caseDir = resolveCaseDir();
if (!fs.existsSync(path.join(caseDir, 'input', 'input.json'))) {
	addon.destroy(handle);
	console.error('Missing input.json under ' + caseDir);
	console.error('Pass the same HD case as gouqu1, e.g. --case "' +
		path.join(repoRoot, 'server', 'data', 'dayudu') + '"');
	process.exit(1);
}

(async function main() {
	if (!loadCase(handle, caseDir)) {
		const detail = typeof addon.lastError === 'function' ? addon.lastError() : '';
		addon.destroy(handle);
		console.error(detail || 'loadCase failed');
		process.exit(1);
	}
	if (typeof addon.getInfoJson === 'function') {
		console.log(addon.getInfoJson(handle));
	}
	if (inspectOnly) {
		if (typeof addon.getDemandJson === 'function') {
			const demand = JSON.parse(addon.getDemandJson(handle));
			console.log('demand embedded=' + !!demand.embedded +
				' objects=' + demand.objectCount + ' stamps=' + demand.stampCount);
		}
		if (typeof addon.getStatusJson === 'function') {
			console.log(addon.getStatusJson(handle));
		}
		addon.destroy(handle);
		console.log('Node addon inspect: PASS case=' + caseDir);
		process.exit(0);
	}
	const solved = await addon.solveSparsity(handle);
	if (!solved) {
		addon.destroy(handle);
		process.exit(2);
	}
	const action = addon.getActionJson(handle);
	const passed = typeof action === 'string' && action.length > 2;
	addon.destroy(handle);
	console.log('Node addon sparsity: ' + (passed ? 'PASS' : 'FAIL') + ' case=' + caseDir);
	process.exit(passed ? 0 : 3);
})().catch((err) => {
	try { addon.destroy(handle); } catch (_) {}
	console.error(err);
	process.exit(2);
});
