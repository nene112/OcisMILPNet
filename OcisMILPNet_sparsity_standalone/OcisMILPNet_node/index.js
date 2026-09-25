'use strict';

const fs = require('fs');
const path = require('path');

function resolveAddon() {
	if (process.env.OCIS_NODE_ADDON && fs.existsSync(process.env.OCIS_NODE_ADDON)) {
		return process.env.OCIS_NODE_ADDON;
	}
	const roots = [
		path.join(__dirname, '..', 'build-vs2019', 'OcisMILPNet_node', 'Release'),
		path.join(__dirname, '..', 'build', 'OcisMILPNet_node', 'Release'),
	];
	for (const dir of roots) {
		const candidate = path.join(dir, 'OcisMILPNet.node');
		if (fs.existsSync(candidate)) return candidate;
	}
	throw new Error(
		'OcisMILPNet.node not found. Build OcisMILPNetNode (Release) or set OCIS_NODE_ADDON.'
	);
}

module.exports = require(resolveAddon());
module.exports.resolveAddon = resolveAddon;
