/**
 * 小程序后端暴力测试（20 个用例 + 并发阶梯 + 巴法云网络 RTT）
 *
 * 本地逻辑层用内存版 wx-server-sdk 跑真实云函数代码；
 * 网络层直接用 HTTPS 打巴法云（需要 BEMFA_REAL_UID，缺省跳过）。
 *
 * 运行：
 *   node cloudbase/tests/stress.test.js
 *   BEMFA_REAL_UID=xxx node cloudbase/tests/stress.test.js
 *
 * 输出：cloudbase/tests/stress-results.json
 */
const Module = require('module')
const http = require('http')
const https = require('https')
const fs = require('fs')
const path = require('path')
const fake = require('./fake-cloud.js')

const originalLoad = Module._load
Module._load = function (request) {
	if (request === 'wx-server-sdk') return fake.cloud
	return originalLoad.apply(this, arguments)
}

const FUNCTIONS = path.resolve(__dirname, '..', 'cloudfunctions')
const results = {
	generatedAt: new Date().toISOString(),
	cases: [],
	concurrency: [],
	network: [],
	summary: {}
}

function nowMs() {
	return Number(process.hrtime.bigint() / 1000000n)
}

async function runCase(id, name, fn) {
	const started = nowMs()
	let ok = false
	let detail = ''
	try {
		const out = await fn()
		ok = !!(out && out.ok)
		detail = (out && out.detail) || ''
	} catch (error) {
		ok = false
		detail = 'EXCEPTION: ' + ((error && error.message) || error)
	}
	const ms = Math.max(1, nowMs() - started)
	results.cases.push({ id, name, ms, ok, detail })
	console.log((ok ? 'PASS ' : 'FAIL ') + String(id).padStart(2, '0') + ' ' + name + '  ' + ms + 'ms' + (detail ? '  ' + detail : ''))
}

function postJson(urlString, payload, timeoutMs) {
	return new Promise((resolve, reject) => {
		const url = new URL(urlString)
		const body = JSON.stringify(payload)
		const req = https.request({
			hostname: url.hostname,
			port: 443,
			path: url.pathname,
			method: 'POST',
			headers: {
				'Content-Type': 'application/json',
				'Content-Length': Buffer.byteLength(body)
			},
			timeout: timeoutMs || 10000
		}, (res) => {
			let raw = ''
			res.setEncoding('utf8')
			res.on('data', (chunk) => { raw += chunk })
			res.on('end', () => resolve({ status: res.statusCode, body: raw }))
		})
		req.on('timeout', () => req.destroy(new Error('timeout')))
		req.on('error', reject)
		req.write(body)
		req.end()
	})
}

async function main() {
	fake.reset()
	fake.state.openid = 'stress-user'

	// 巴法云逻辑层用本地假服务
	let latest = { msg: '{}', unix: 1, online: true }
	const bemfaServer = http.createServer((req, res) => {
		const url = new URL(req.url, 'http://localhost')
		const send = (payload) => {
			res.writeHead(200, { 'Content-Type': 'application/json' })
			res.end(JSON.stringify(payload))
		}
		if (url.pathname === '/vb/api/v2/topicInfo') {
			send({ code: 0, msg: 'success', data: latest })
			return
		}
		if (url.pathname === '/va/postJsonMsg' || url.pathname === '/v1/createTopic') {
			send({ code: 0, message: 'OK' })
			return
		}
		res.writeHead(404)
		res.end('{}')
	})
	await new Promise((resolve) => bemfaServer.listen(0, '127.0.0.1', resolve))
	const bemfaPort = bemfaServer.address().port

	process.env.BEMFA_UID = 'stress-uid'
	process.env.BEMFA_BASE = 'http://127.0.0.1:' + bemfaPort
	process.env.BEMFA_PRO_BASE = 'http://127.0.0.1:' + bemfaPort

	const system = require(path.join(FUNCTIONS, 'system/index.js'))
	const device = require(path.join(FUNCTIONS, 'device/index.js'))
	const bemfaPath = require.resolve(path.join(FUNCTIONS, 'bemfa/index.js'))
	delete require.cache[bemfaPath]
	const bemfa = require(bemfaPath)

	const created = await system.main({
		action: 'create',
		payload: {
			name: '压测系统',
			sensors: [
				{ key: 'temperature', label: '温度', unit: 'C' },
				{ key: 'smoke', label: '烟雾', unit: 'ppm' }
			],
			controls: [
				{ key: 'fan', label: '排风', type: 'switch' },
				{ key: 'power', label: '断电', type: 'switch' },
				{ key: 'level', label: '档位', type: 'slider', max: 100 }
			]
		}
	})
	const sys = created.system

	const bemfaSys = (await system.main({
		action: 'create',
		payload: {
			name: '巴法压测',
			sensors: [{ key: 'temperature', label: '温度', unit: 'C' }],
			bemfa_topic: 'stress001'
		}
	})).system

	await runCase(1, '超长名称 5000 字', async () => {
		const res = await system.main({ action: 'create', payload: { name: '超'.repeat(5000), sensors: [{ key: 't', label: 't' }] } })
		return { ok: res.ok && res.system.name.length <= 40, detail: 'nameLen=' + (res.system && res.system.name.length) }
	})

	await runCase(2, '传感器 500 个', async () => {
		const sensors = Array.from({ length: 500 }, (_, i) => ({ key: 's' + i, label: 's' + i }))
		const res = await system.main({ action: 'create', payload: { name: '多传感器', sensors } })
		return { ok: res.ok && res.system.sensors.length === 40, detail: 'len=' + res.system.sensors.length }
	})

	await runCase(3, '非法 key（中文/符号）', async () => {
		const res = await system.main({ action: 'create', payload: { name: '非法key', sensors: [{ key: '温度#$%', label: '温度' }] } })
		const key = res.system.sensors[0].key
		return { ok: res.ok && /^[a-z0-9_]+$/.test(key), detail: 'key=' + key }
	})

	await runCase(4, '重复 key 去重', async () => {
		const res = await system.main({ action: 'create', payload: { name: '重复', sensors: [{ key: 'x', label: 'a' }, { key: 'x', label: 'b' }] } })
		const keys = res.system.sensors.map((s) => s.key)
		return { ok: res.ok && new Set(keys).size === keys.length, detail: keys.join(',') }
	})

	await runCase(5, '滑条 max=999999', async () => {
		const res = await system.main({ action: 'create', payload: { name: '超大max', controls: [{ key: 'v', label: 'v', type: 'slider', max: 999999 }] } })
		return { ok: res.ok && res.system.controls[0].max === 1000, detail: 'max=' + res.system.controls[0].max }
	})

	await runCase(6, '空 payload', async () => {
		const res = await system.main({ action: 'create', payload: {} })
		return { ok: res.code === 'EMPTY_PAYLOAD' || res.code === 'INVALID_NAME', detail: res.code }
	})

	await runCase(7, '未知控制项', async () => {
		const res = await system.main({ action: 'control', systemId: sys._id, controlKey: 'nope', command: { value: 1 } })
		return { ok: res.code === 'UNKNOWN_CONTROL', detail: res.code }
	})

	await runCase(8, '越权控制', async () => {
		fake.state.openid = 'attacker'
		const res = await system.main({ action: 'control', systemId: sys._id, controlKey: 'fan', command: { value: true } })
		fake.state.openid = 'stress-user'
		return { ok: res.code === 'FORBIDDEN', detail: res.code }
	})

	await runCase(9, '越权删除', async () => {
		fake.state.openid = 'attacker'
		const res = await system.main({ action: 'remove', systemId: sys._id })
		fake.state.openid = 'stress-user'
		return { ok: res.code === 'FORBIDDEN', detail: res.code }
	})

	await runCase(10, '上报 2000 条读数', async () => {
		const readings = Array.from({ length: 2000 }, (_, i) => ({ key: 'temperature', value: i }))
		const res = await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: sys.access_key, readings }) })
		const body = JSON.parse(res.body)
		return { ok: res.statusCode === 200 && body.accepted <= 50, detail: 'accepted=' + body.accepted }
	})

	await runCase(11, '10KB 字符串值', async () => {
		const res = await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: sys.access_key, readings: [{ key: 'temperature', value: 'x'.repeat(10000) }] }) })
		const body = JSON.parse(res.body)
		return { ok: res.statusCode === 200 && body.accepted === 0, detail: 'accepted=' + body.accepted }
	})

	await runCase(12, '对象/数组值', async () => {
		const res = await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: sys.access_key, readings: [{ key: 'temperature', value: { x: 1 } }, { key: 'smoke', value: [1, 2] }] }) })
		const body = JSON.parse(res.body)
		return { ok: res.statusCode === 200 && body.accepted === 0, detail: 'accepted=' + body.accepted }
	})

	await runCase(13, '重复 key 只写一次', async () => {
		await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: sys.access_key, readings: [{ key: 'temperature', value: 1 }, { key: 'temperature', value: 2 }] }) })
		const rows = (await fake.cloud.database().collection('sensor_data').get()).data.filter((r) => r.system_id === sys._id && r.key === 'temperature')
		return { ok: rows.length === 1, detail: 'rows=' + rows.length }
	})

	await runCase(14, '未知传感器 key', async () => {
		const res = await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: sys.access_key, readings: [{ key: 'hacker', value: 1 }] }) })
		const body = JSON.parse(res.body)
		return { ok: body.accepted === 0 && body.unknown.indexOf('hacker') >= 0, detail: 'unknown=' + body.unknown.join(',') }
	})

	await runCase(15, '无效 access_key', async () => {
		const res = await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'report' }, body: JSON.stringify({ key: 'wk_invalid', readings: [] }) })
		return { ok: res.statusCode === 401, detail: 'status=' + res.statusCode }
	})

	await runCase(16, '非法告警类型/级别', async () => {
		await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'alert' }, body: JSON.stringify({ key: sys.access_key, type: 'weird', level: 'nope', message: 'x' }) })
		const alerts = (await fake.cloud.database().collection('alerts').get()).data
		const last = alerts[alerts.length - 1]
		return { ok: last.level === 'warn' && last.type === 'weird', detail: 'level=' + last.level }
	})

	await runCase(17, '500 字告警消息', async () => {
		await device.main({ httpMethod: 'POST', queryStringParameters: { action: 'alert' }, body: JSON.stringify({ key: sys.access_key, type: 'tilt', message: 'x'.repeat(500) }) })
		const alerts = (await fake.cloud.database().collection('alerts').get()).data
		const last = alerts[alerts.length - 1]
		return { ok: last.message.length <= 120, detail: 'len=' + last.message.length }
	})

	await runCase(18, '巴法云非 JSON 消息', async () => {
		latest = { msg: 'not-a-json', unix: 5000, online: true }
		const res = await bemfa.main({ action: 'sync', systemId: bemfaSys._id })
		return { ok: res.ok === true && res.applied === 0 && /JSON/.test(res.error || ''), detail: res.error }
	})

	await runCase(19, '同一 unix 去重', async () => {
		latest = { msg: JSON.stringify({ readings: [{ key: 'temperature', value: 30 }] }), unix: 6000, online: true }
		const first = await bemfa.main({ action: 'sync', systemId: bemfaSys._id })
		const second = await bemfa.main({ action: 'sync', systemId: bemfaSys._id })
		return { ok: first.applied === 1 && second.applied === 0, detail: first.applied + '/' + second.applied }
	})

	await runCase(20, '100KB 单条消息', async () => {
		latest = { msg: JSON.stringify({ readings: [{ key: 'temperature', value: 'x'.repeat(100000) }] }), unix: 7000, online: true }
		const res = await bemfa.main({ action: 'sync', systemId: bemfaSys._id })
		return { ok: res.ok === true && res.applied === 0, detail: 'applied=' + res.applied }
	})

	// ---------------- 并发阶梯 ----------------
	for (const n of [1, 5, 10, 20, 40]) {
		const started = nowMs()
		const responses = await Promise.all(Array.from({ length: n }, (_, i) =>
			device.main({
				httpMethod: 'POST',
				queryStringParameters: { action: 'report' },
				body: JSON.stringify({ key: sys.access_key, readings: [{ key: 'temperature', value: 20 + i }] })
			})
		))
		const ms = Math.max(1, nowMs() - started)
		const success = responses.filter((r) => r.statusCode === 200).length
		results.concurrency.push({ n, ms, avgMs: Math.round((ms / n) * 100) / 100, success, total: n })
		console.log('CONCURRENCY n=' + n + '  total=' + ms + 'ms  avg=' + (ms / n).toFixed(2) + 'ms  success=' + success + '/' + n)
	}

	// ---------------- 巴法云真实 RTT ----------------
	const realUid = String(process.env.BEMFA_REAL_UID || '').trim()
	if (realUid) {
		const sizes = [64, 96, 120, 128, 132, 140, 160, 200, 256, 512]
		for (let i = 0; i < 20; i += 1) {
			const bytes = sizes[i % sizes.length]
			const msg = 'x'.repeat(bytes)
			const started = nowMs()
			try {
				const res = await postJson('https://apis.bemfa.com/va/postJsonMsg', {
					uid: realUid,
					topic: 'labsensor004stress',
					type: 3,
					msg
				})
				const ms = Math.max(1, nowMs() - started)
				let code = null
				let message = ''
				try {
					const parsed = JSON.parse(res.body)
					code = parsed.code
					message = parsed.message || parsed.msg || ''
				} catch (error) { code = null }
				results.network.push({ bytes, ms, ok: res.status === 200 && code === 0, code, message })
			} catch (error) {
				results.network.push({ bytes, ms: Math.max(1, nowMs() - started), ok: false, code: null, message: 'EXCEPTION' })
			}
		}
		console.log('NETWORK samples=' + results.network.length)
	} else {
		console.log('NETWORK skipped (no BEMFA_REAL_UID)')
	}

	bemfaServer.close()

	const passed = results.cases.filter((c) => c.ok).length
	results.summary = {
		total: results.cases.length,
		passed,
		failed: results.cases.length - passed,
		avgCaseMs: Math.round((results.cases.reduce((sum, c) => sum + c.ms, 0) / results.cases.length) * 100) / 100,
		maxCaseMs: Math.max.apply(null, results.cases.map((c) => c.ms)),
		concurrencyMax: results.concurrency.length ? results.concurrency[results.concurrency.length - 1].n : 0
	}

	fs.writeFileSync(path.join(__dirname, 'stress-results.json'), JSON.stringify(results, null, 2))
	console.log('\nSUMMARY ' + JSON.stringify(results.summary))
	console.log('written -> cloudbase/tests/stress-results.json')
}

main().catch((error) => {
	console.error('stress run failed', error)
	process.exit(1)
})
