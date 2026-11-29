/**
 * 云函数 device —— 给硬件用的 HTTP 接口
 *
 * 绑定到云开发「HTTP 访问服务」后，用 ?action= 区分两个动作：
 *   POST  <endpoint>?action=report           上报读数
 *   GET   <endpoint>?action=commands&key=xxx 拉取待执行的控制指令
 *
 * 鉴权只依赖 systems.access_key；因此这个路径必须关闭云开发的身份验证，
 * 并且 access_key 不要外泄（详情页可以复制，不要截图发到公开场合）。
 */
const cloud = require('wx-server-sdk')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const db = cloud.database()
const _ = db.command

const MAX_READINGS = 50
const MAX_VALUE_LENGTH = 200
const MAX_COMMANDS = 10

// 告警类型：fall=确认摔倒，tilt=设备被碰倒待确认，no_response=呼叫无响应，info=普通记录
const ALERT_LEVELS = ['info', 'warn', 'critical']
const ALERT_DEFAULTS = {
	fall: 'critical',
	no_response: 'critical',
	tilt: 'warn',
	info: 'info'
}
const ALERT_MESSAGES = {
	fall: '检测到人员跌倒',
	no_response: '呼叫后无响应',
	tilt: '设备被碰倒，请确认现场情况',
	info: '设备事件'
}

function reply(statusCode, payload) {
	return {
		statusCode,
		headers: {
			'Content-Type': 'application/json; charset=utf-8',
			'Access-Control-Allow-Origin': '*',
			'Access-Control-Allow-Headers': '*',
			'Access-Control-Allow-Methods': '*',
			'Cache-Control': 'no-store'
		},
		body: JSON.stringify(payload === undefined ? {} : payload)
	}
}

// 兼容旧版 API 网关（httpMethod/path）和新版 CloudBase 网关（requestContext.http）
function parseRequest(event) {
	const ctx = (event && event.requestContext && event.requestContext.http) || {}
	const method = String((event && event.httpMethod) || ctx.method || 'GET').toUpperCase()
	const path = String((event && event.path) || ctx.path || '/')

	let body = (event && event.body) || ''
	if (event && event.isBase64Encoded && body) {
		body = Buffer.from(body, 'base64').toString('utf8')
	}
	let json = {}
	if (body) {
		try {
			json = JSON.parse(body)
		} catch (error) {
			json = {}
		}
	}

	const query = (event && event.queryStringParameters) || {}
	let action = String(query.action || '').toLowerCase()
	if (!action) {
		if (/\/commands\/?$/.test(path)) action = 'commands'
		else if (/\/report\/?$/.test(path)) action = 'report'
	}

	return { method, path, query, body: json, action }
}

async function findSystemByKey(key) {
	const accessKey = String(key || '').trim()
	if (!/^wk_[a-z0-9_]{6,64}$/i.test(accessKey)) return null
	const res = await db.collection('systems').where({ access_key: accessKey }).limit(1).get()
	const doc = res && res.data && res.data[0]
	return doc || null
}

function normalizeValue(value) {
	if (value === null) return { ok: true, value: null }
	if (typeof value === 'boolean') return { ok: true, value }
	if (typeof value === 'number') {
		if (!isFinite(value)) return { ok: false }
		return { ok: true, value }
	}
	if (typeof value === 'string') {
		if (value.length > MAX_VALUE_LENGTH) return { ok: false }
		return { ok: true, value }
	}
	return { ok: false }
}

async function report(system, body) {
	const readings = body && body.readings
	if (!Array.isArray(readings) || readings.length === 0) {
		return reply(400, { ok: false, error: 'readings 必须是非空数组' })
	}

	const known = new Set((system.sensors || []).map((item) => item && item.key).filter(Boolean))
	const unitOf = {}
	;(system.sensors || []).forEach((item) => {
		if (item && item.key) unitOf[item.key] = item.unit || ''
	})

	const unknown = []
	const accepted = []
	const seen = new Set()

	readings.slice(0, MAX_READINGS).forEach((item) => {
		if (!item || typeof item.key !== 'string') return
		const key = item.key.trim()
		if (!known.has(key)) {
			unknown.push(key)
			return
		}
		const normalized = normalizeValue(item.value)
		if (!normalized.ok) {
			unknown.push(key)
			return
		}
		if (seen.has(key)) return
		seen.add(key)
		accepted.push({ key, value: normalized.value, unit: unitOf[key] || '' })
	})

	if (accepted.length === 0) {
		return reply(200, { ok: true, accepted: 0, unknown })
	}

	// _id 固定成 systemId__key，天然保证 (system_id,key) 唯一，重复上报就是覆盖
	await Promise.all(accepted.map((item) =>
		db.collection('sensor_data').doc(system._id + '__' + item.key).set({
			data: {
				_openid: system._openid,
				system_id: system._id,
				key: item.key,
				value: item.value,
				unit: item.unit,
				online: true,
				updated_at: db.serverDate()
			}
		})
	))

	await db.collection('systems').doc(system._id).update({
		data: { last_report_at: db.serverDate() }
	})

	return reply(200, { ok: true, accepted: accepted.length, unknown, at: Date.now() })
}

async function raiseAlert(system, body) {
	const type = String(body.type || 'info').trim().toLowerCase()
	const level = ALERT_LEVELS.indexOf(body.level) >= 0
		? body.level
		: (ALERT_DEFAULTS[type] || 'warn')
	const message = (String(body.message || '').trim() || ALERT_MESSAGES[type] || ALERT_MESSAGES.info).slice(0, 120)
	const posture = String(body.posture || '').trim().slice(0, 20)

	const res = await db.collection('alerts').add({
		data: {
			_openid: system._openid,
			system_id: system._id,
			type,
			level,
			message,
			posture,
			acked: false,
			created_at: db.serverDate()
		}
	})

	await db.collection('systems').doc(system._id).update({
		data: {
			last_alert_at: db.serverDate(),
			last_alert_level: level,
			last_alert_acked: false
		}
	})

	return reply(200, { ok: true, id: res._id })
}

async function commands(system) {	const res = await db.collection('control_log')
		.where({ system_id: system._id, delivered: _.neq(true) })
		.orderBy('created_at', 'asc')
		.limit(MAX_COMMANDS)
		.get()

	const rows = (res && res.data) || []
	if (rows.length === 0) return reply(200, { ok: true, commands: [] })

	const ids = rows.map((row) => row._id)
	await db.collection('control_log').where({ _id: _.in(ids) }).update({
		data: { delivered: true, delivered_at: db.serverDate() }
	})

	return reply(200, {
		ok: true,
		commands: rows.map((row) => {
			let parsed = {}
			try {
				parsed = JSON.parse(row.command || '{}')
			} catch (error) {
				parsed = {}
			}
			return {
				id: row._id,
				control_key: row.control_key,
				type: parsed.type || 'unknown',
				value: parsed.value,
				created_at: row.created_at || null
			}
		})
	})
}

exports.main = async (event) => {
	const req = parseRequest(event)

	if (req.method === 'OPTIONS') {
		return reply(204, {})
	}

	const key = req.body.key || req.query.key
	const system = await findSystemByKey(key)
	if (!system) {
		return reply(401, { ok: false, error: 'access_key 无效' })
	}

	try {
		if (req.action === 'commands') {
			return await commands(system)
		}
		if (req.action === 'report') {
			if (req.method !== 'POST') {
				return reply(405, { ok: false, error: '上报请用 POST' })
			}
			return await report(system, req.body)
		}
		if (req.action === 'alert') {
			if (req.method !== 'POST') {
				return reply(405, { ok: false, error: '告警请用 POST' })
			}
			return await raiseAlert(system, req.body)
		}
		return reply(400, { ok: false, error: '未知 action，可用 report / commands / alert' })
	} catch (error) {
		console.error('[device] failed', req.action, error)
		return reply(500, { ok: false, error: '服务端错误' })
	}
}
