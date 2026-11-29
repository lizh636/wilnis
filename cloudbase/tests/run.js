#!/usr/bin/env node
/**
 * 验证入口
 *
 *   node cloudbase/tests/run.js
 *       离线自检：云函数逻辑 + 客户端纯函数（不需要云环境）
 *
 *   node cloudbase/tests/run.js --endpoint https://xxx/device
 *       额外做接口冒烟：用无效 access_key 探测路由与鉴权是否生效（不写数据）
 *
 *   node cloudbase/tests/run.js --endpoint https://xxx/device --key wk_xxx
 *       再验证真实密钥能拉取指令
 *
 * 不建议用 --key 做上报测试，除非你接受详情页多出一条读数；需要时用 --report <sensorKey>。
 */
const { spawnSync } = require('child_process')
const fs = require('fs')
const os = require('os')
const path = require('path')
const https = require('https')
const http = require('http')

const ROOT = path.resolve(__dirname, '..', '..')
const TESTS = __dirname

function arg(name) {
	const index = process.argv.indexOf('--' + name)
	return index >= 0 ? process.argv[index + 1] : ''
}

function runNode(args, cwd) {
	const result = spawnSync(process.execPath, args, { cwd, stdio: 'inherit' })
	return result.status === 0
}

function runOffline() {
	console.log('\n=== 1/2 云函数逻辑（内存数据库 + 本地假模型服务）===\n')
	const cloudOk = runNode([path.join(TESTS, 'cloud-functions.test.js')], ROOT)

	console.log('\n=== 2/2 客户端纯函数 ===\n')
	const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'wellness-test-'))
	try {
		fs.writeFileSync(path.join(temp, 'package.json'), '{"type":"module"}')
		const UTILS = fs.existsSync(path.join(ROOT, 'miniprogram', 'utils'))
			? path.join(ROOT, 'miniprogram', 'utils')
			: path.join(ROOT, 'utils')
		fs.mkdirSync(path.join(temp, 'utils'))
		fs.readdirSync(UTILS)
			.filter((file) => file.endsWith('.js'))
			.forEach((file) => {
				fs.copyFileSync(path.join(UTILS, file), path.join(temp, 'utils', file))
			})
		fs.copyFileSync(path.join(TESTS, 'client-utils.test.mjs'), path.join(temp, 'client-utils.test.mjs'))
		const clientOk = runNode([path.join(temp, 'client-utils.test.mjs')], temp)
		return cloudOk && clientOk
	} finally {
		fs.rmSync(temp, { recursive: true, force: true })
	}
}

function request(url, options, body) {
	return new Promise((resolve, reject) => {
		const lib = url.startsWith('https:') ? https : http
		const req = lib.request(url, { method: options.method, headers: options.headers, timeout: 15000 }, (res) => {
			let raw = ''
			res.setEncoding('utf8')
			res.on('data', (chunk) => { raw += chunk })
			res.on('end', () => resolve({ status: res.statusCode, body: raw }))
		})
		req.on('timeout', () => req.destroy(new Error('请求超时')))
		req.on('error', reject)
		if (body) req.write(body)
		req.end()
	})
}

function withAction(endpoint, action, extra) {
	const base = endpoint.replace(/\?+$/, '')
	const sep = base.indexOf('?') >= 0 ? '&' : '?'
	const query = 'action=' + action + (extra ? '&' + extra : '')
	return base + sep + query
}

async function runRemote() {
	const endpoint = arg('endpoint').trim()
	if (!endpoint) return true
	if (!/^https?:\/\//.test(endpoint)) {
		console.log('--endpoint 需要是完整 URL，例如 https://xxx.service.tcloudbase.com/device')
		return false
	}

	console.log('\n=== 3/3 接口冒烟：' + endpoint + ' ===\n')
	let ok = true
	const mark = (name, cond, detail) => {
		console.log((cond ? 'PASS ' : 'FAIL ') + name + (cond ? '' : '  ' + JSON.stringify(detail)))
		if (!cond) ok = false
	}

	try {
		const options = await request(withAction(endpoint, 'report'), { method: 'OPTIONS', headers: {} })
		mark('OPTIONS 预检返回 204', options.status === 204, options.status)

		const bad = await request(
			withAction(endpoint, 'report'),
			{ method: 'POST', headers: { 'Content-Type': 'application/json' } },
			JSON.stringify({ key: 'wk_invalid_probe', readings: [] })
		)
		let badJson = null
		try { badJson = JSON.parse(bad.body) } catch (error) { badJson = null }
		mark('无效密钥返回 401 JSON', bad.status === 401 && !!badJson && badJson.ok === false, bad.body.slice(0, 200))
		mark('401 文案是 access_key 无效', !!badJson && /access_key/.test(String(badJson.error)), badJson)

		const badCmd = await request(withAction(endpoint, 'commands', 'key=wk_invalid_probe'), { method: 'GET', headers: {} })
		mark('指令接口同样鉴权', badCmd.status === 401, badCmd.status)
	} catch (error) {
		console.log('FAIL 请求失败：' + (error && error.message))
		return false
	}

	const key = arg('key').trim()
	if (key) {
		try {
			const res = await request(withAction(endpoint, 'commands', 'key=' + encodeURIComponent(key)), { method: 'GET', headers: {} })
			let json = null
			try { json = JSON.parse(res.body) } catch (error) { json = null }
			mark('有效密钥可拉取指令', res.status === 200 && !!json && json.ok === true && Array.isArray(json.commands), res.body.slice(0, 200))
		} catch (error) {
			console.log('FAIL 指令拉取失败：' + (error && error.message))
			ok = false
		}
	}

	return ok
}

async function main() {
	const offlineOk = runOffline()
	const remoteOk = await runRemote()

	console.log('\n' + (offlineOk && remoteOk ? '✅ 全部通过' : '❌ 存在失败项'))
	if (!arg('endpoint')) {
		console.log('提示：部署完云函数后，加上 --endpoint <HTTP访问服务地址> 再做一次接口冒烟。')
	}
	process.exit(offlineOk && remoteOk ? 0 : 1)
}

main()
