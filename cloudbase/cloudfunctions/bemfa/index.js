/**
 * 云函数 bemfa —— 从巴法云拉取消息，写入云数据库
 *
 * 为什么放在云函数里：
 *   1. 巴法云的 uid 是用户私钥，绝不能下发到小程序；
 *   2. 小程序不能直连 MQTT，而巴法云提供 HTTP 拉取接口（getmsg）；
 *   3. 拉到的数据写进云数据库后，小程序沿用现有的读取逻辑，不用改。
 *
 * 环境变量：
 *   BEMFA_UID   巴法云控制台的用户私钥（必填）
 *   BEMFA_BASE  可选，默认 https://apis.bemfa.com（测试时可指向本地假服务）
 *
 * 设备要发布的消息格式（二选一）：
 *   {"readings":[{"key":"temperature","value":25.6},{"key":"smoke","value":120}]}
 *   {"temperature":25.6,"smoke":120}
 * 可选告警：
 *   {"readings":[...],"alert":{"type":"smoke","level":"critical","message":"烟雾浓度超限"}}
 */
const cloud = require('wx-server-sdk')
const https = require('https')
const http = require('http')
const NodeURL = require('url').URL

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const db = cloud.database()
const _ = db.command

const UID = String(process.env.BEMFA_UID || '').trim()
const BASE = String(process.env.BEMFA_BASE || 'https://apis.bemfa.com').replace(/\/+$/, '')
const PRO_BASE = String(process.env.BEMFA_PRO_BASE || 'https://pro.bemfa.com').replace(/\/+$/, '')
const ALERT_LEVELS = ['info', 'warn', 'critical']
// 巴法云单条消息上限 128 字节，设备可用短 key 压缩报文
const KEY_ALIASES = {
	t: 'temperature',
	h: 'humidity',
	s: 'smoke',
	f: 'flame',
	w: 'water',
	ps: 'power_state',
	fs: 'fan_state'
}

// POST JSON 到巴法云接口
function postJson(urlString, payload, timeoutMs) {
	return new Promise((resolve, reject) => {
		let url
		try {
			url = new NodeURL(urlString)
		} catch (error) {
			reject(new Error('巴法云地址不合法'))
			return
		}
		const lib = url.protocol === 'http:' ? http : https
		const body = JSON.stringify(payload)
		const req = lib.request({
			protocol: url.protocol,
			hostname: url.hostname,
			port: url.port || (url.protocol === 'http:' ? 80 : 443),
			path: url.pathname + url.search,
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
		req.on('timeout', () => req.destroy(new Error('请求巴法云超时')))
		req.on('error', (error) => reject(error))
		req.write(body)
		req.end()
	})
}

async function callBemfa(url, payload) {
	const res = await postJson(url, payload)
	if (res.status < 200 || res.status >= 300) throw new Error('巴法云返回 HTTP ' + res.status)
	let parsed
	try {
		parsed = JSON.parse(res.body)
	} catch (error) {
		throw new Error('巴法云返回的不是 JSON')
	}
	return parsed || {}
}

function publishMessage(topic, type, msg) {
	return callBemfa(BASE + '/va/postJsonMsg', { uid: UID, topic, type, msg })
}

function createTopic(topic, type) {
	return callBemfa(PRO_BASE + '/v1/createTopic', { uid: UID, topic, type })
}

function requestJson(urlString, options) {
	return new Promise((resolve, reject) => {
		let url
		try {
			url = new NodeURL(urlString)
		} catch (error) {
			reject(new Error('URL 不是合法地址'))
			return
		}
		let timeoutMs = 10000
		let method = 'GET'
		let headers = {}
		let body = null
		if (typeof options === 'number') {
			timeoutMs = options
		} else if (options && typeof options === 'object') {
			timeoutMs = Number(options.timeout) || 10000
			method = options.method || 'GET'
			headers = options.headers || {}
			body = options.body || null
		}
		const lib = url.protocol === 'http:' ? http : https
		const req = lib.request({
			protocol: url.protocol,
			hostname: url.hostname,
			port: url.port || (url.protocol === 'http:' ? 80 : 443),
			path: url.pathname + url.search,
			method,
			headers,
			timeout: timeoutMs
		}, (res) => {
			let raw = ''
			res.setEncoding('utf8')
			res.on('data', (chunk) => { raw += chunk })
			res.on('end', () => resolve({ status: res.statusCode, body: raw }))
		})
		req.on('timeout', () => req.destroy(new Error('请求超时')))
		req.on('error', (error) => reject(error))
		if (body) req.write(body)
		req.end()
	})
}

// 取主题的最新一条消息（getmsg 对 API 推送的历史为空，topicInfo 更可靠）
async function getLatestMessage(topic, type) {
	const url = BASE + '/vb/api/v2/topicInfo'
		+ '?openID=' + encodeURIComponent(UID)
		+ '&type=' + encodeURIComponent(type)
		+ '&topic=' + encodeURIComponent(topic)
	const res = await requestJson(url)
	if (res.status < 200 || res.status >= 300) {
		throw new Error('巴法云返回 HTTP ' + res.status)
	}
	let parsed
	try {
		parsed = JSON.parse(res.body)
	} catch (error) {
		throw new Error('巴法云返回的不是 JSON')
	}
	if (!parsed || parsed.code !== 0) {
		const message = parsed && (parsed.message || parsed.msg)
		throw new Error('巴法云接口错误：' + (message || '未知'))
	}
	const data = parsed.data
	if (!data || !data.msg) return null
	return {
		msg: data.msg,
		unix: Number(data.unix) || 0,
		online: !!data.online
	}
}

// 图云：查图片主题的最新图片 URL
async function getLatestImage(topic) {
	const url = BASE + '/vb/api/v1/imagesTopicList'
		+ '?openID=' + encodeURIComponent(UID)
		+ '&topicID=' + encodeURIComponent(topic)
	const res = await requestJson(url)
	if (res.status < 200 || res.status >= 300) return null
	let parsed
	try {
		parsed = JSON.parse(res.body)
	} catch (error) {
		return null
	}
	if (!parsed || parsed.code !== 0) return null
	const arr = parsed.data && parsed.data.array
	if (!Array.isArray(arr) || arr.length === 0) return null
	const first = arr[0]
	if (!first || !first.url) return null
	return { url: String(first.url), time: String(first.time || '') }
}

// 巴法云时间格式 "2026-11-08 22:00:00"（东八区）
function parseBemfaTime(text) {
	const m = /^(\d{4})-(\d{2})-(\d{2}) (\d{2}):(\d{2}):(\d{2})$/.exec(String(text || ''))
	if (!m) return null
	const date = new Date(m[1] + '-' + m[2] + '-' + m[3] + 'T' + m[4] + ':' + m[5] + ':' + m[6] + '+08:00')
	return isNaN(date.getTime()) ? null : date
}

// 把一条消息解析成 readings + alert，兼容两种格式
function parseMessage(msg) {
	// TCP 协议的消息可能带结尾的 #
	const text = String(msg || '').trim().replace(/#+$/, '').trim()
	let payload
	try {
		payload = JSON.parse(text)
	} catch (error) {
		return null
	}
	if (!payload || typeof payload !== 'object') return null

	let readings = []
	if (Array.isArray(payload.readings)) {
		readings = payload.readings
	} else {
		readings = Object.keys(payload)
			.filter((key) => key !== 'alert')
			.map((key) => ({ key, value: payload[key] }))
	}
	return { readings, alert: payload.alert || null }
}

function normalizeValue(value) {
	if (value === null) return { ok: true, value: null }
	if (typeof value === 'boolean') return { ok: true, value }
	if (typeof value === 'number') return isFinite(value) ? { ok: true, value } : { ok: false }
	if (typeof value === 'string') return value.length <= 200 ? { ok: true, value } : { ok: false }
	return { ok: false }
}

async function getOwnedSystem(systemId, openid) {
	if (!systemId) throw new Error('缺少 systemId')
	let doc
	try {
		const res = await db.collection('systems').doc(String(systemId)).get()
		doc = res && res.data
	} catch (error) {
		throw new Error('系统不存在或已被删除')
	}
	if (!doc) throw new Error('系统不存在或已被删除')
	if (doc._openid !== openid) throw new Error('没有权限操作这个系统')
	return doc
}

async function raiseAlert(system, alert) {
	const type = String(alert.type || 'info').trim().toLowerCase()
	const level = ALERT_LEVELS.indexOf(alert.level) >= 0 ? alert.level : 'warn'
	const message = String(alert.message || '').trim().slice(0, 120) || '设备告警'
	await db.collection('alerts').add({
		data: {
			_openid: system._openid,
			system_id: system._id,
			type,
			level,
			message,
			posture: String(alert.posture || '').slice(0, 20),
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
}

async function syncSystem(system) {
	if (!system.bemfa_topic) {
		return { ok: false, code: 'NO_TOPIC', error: '这个系统还没有配置巴法云主题' }
	}
	const type = Number(system.bemfa_type) === 3 ? 3 : 1
	const cursor = Number(system.bemfa_last_unix) || 0

	const latest = await getLatestMessage(system.bemfa_topic, type)
	if (!latest) {
		return { ok: true, fetched: 0, applied: 0, alerts: 0, lastUnix: cursor, unknown: [] }
	}
	// 同一条消息不重复处理
	if (latest.unix > 0 && latest.unix <= cursor) {
		return { ok: true, fetched: 1, applied: 0, alerts: 0, lastUnix: cursor, unknown: [] }
	}

	const parsed = parseMessage(latest.msg)
	const lastUnix = latest.unix > cursor ? latest.unix : cursor
	if (!parsed) {
		await db.collection('systems').doc(system._id).update({ data: { bemfa_last_unix: lastUnix } })
		return { ok: true, fetched: 1, applied: 0, alerts: 0, lastUnix, unknown: [], error: '消息不是合法 JSON' }
	}

	const known = new Set((system.sensors || []).map((item) => item && item.key).filter(Boolean))
	const unitOf = {}
	;(system.sensors || []).forEach((item) => { if (item && item.key) unitOf[item.key] = item.unit || '' })

	const accepted = []
	const unknown = []
	parsed.readings.slice(0, 50).forEach((item) => {
		if (!item || typeof item.key !== 'string') return
		const rawKey = item.key.trim()
		const key = KEY_ALIASES[rawKey] || rawKey
		if (!known.has(key)) {
			unknown.push(key)
			return
		}
		const normalized = normalizeValue(item.value)
		if (!normalized.ok) return
		accepted.push({ key, value: normalized.value })
	})

	let alertCount = 0
	if (accepted.length > 0) {
		const updatedAt = latest.unix > 0 ? new Date(latest.unix * 1000) : db.serverDate()
		await Promise.all(accepted.map((item) =>
			db.collection('sensor_data').doc(system._id + '__' + item.key).set({
				data: {
					_openid: system._openid,
					system_id: system._id,
					key: item.key,
					value: item.value,
					unit: unitOf[item.key] || '',
					online: true,
					updated_at: updatedAt
				}
			})
		))
	}

	if (parsed.alert && typeof parsed.alert === 'object') {
		await raiseAlert(system, parsed.alert)
		alertCount += 1
	}

	await db.collection('systems').doc(system._id).update({
		data: {
			bemfa_last_unix: lastUnix,
			...(accepted.length > 0 ? { last_report_at: db.serverDate() } : {})
		}
	})

	return {
		ok: true,
		fetched: 1,
		applied: accepted.length > 0 ? 1 : 0,
		alerts: alertCount,
		lastUnix,
		unknown: Array.from(new Set(unknown)).slice(0, 20)
	}
}

// 同步摄像头主题的最新消息：URL 存 camera_url，其余存 camera_text
async function syncCamera(system) {
	if (!system.camera_topic) {
		return { ok: false, code: 'NO_TOPIC', error: '这个系统还没有配置摄像头主题' }
	}
	// 1) 图云图片主题：直接取最新图片 URL
	const image = await getLatestImage(system.camera_topic)
	if (image) {
		const at = parseBemfaTime(image.time) || db.serverDate()
		await db.collection('systems').doc(system._id).update({
			data: { camera_url: image.url, camera_text: '', camera_at: at }
		})
		return {
			ok: true,
			fetched: 1,
			url: image.url,
			text: '',
			at: at instanceof Date ? Math.floor(at.getTime() / 1000) : 0,
			source: 'image'
		}
	}

	// 2) 设备主题：消息本身就是 URL 或状态文字
	const type = Number(system.camera_type) === 3 ? 3 : 1
	const latest = await getLatestMessage(system.camera_topic, type)
	if (!latest) {
		return { ok: true, fetched: 0, url: '', text: '', at: 0, source: 'topic' }
	}
	const text = String(latest.msg || '').trim().replace(/#+$/, '').trim().slice(0, 500)
	const isUrl = /^https?:\/\//i.test(text)
	const at = latest.unix > 0 ? new Date(latest.unix * 1000) : db.serverDate()
	await db.collection('systems').doc(system._id).update({
		data: {
			camera_url: isUrl ? text : '',
			camera_text: isUrl ? '' : text,
			camera_at: at
		}
	})
	return {
		ok: true,
		fetched: 1,
		url: isUrl ? text : '',
		text: isUrl ? '' : text,
		at: latest.unix,
		source: 'topic'
	}
}

// 同步设备通过 MQTT 上报的传感器数据（火焰、空气质量）
const DEVICE_SENSOR_META = {
	air_quality: { label: '空气质量', type: 'boolean' },
	flame: { label: '火焰', type: 'boolean' },
	water_level: { label: '水位', type: 'number', unit: '%' },
	air_level: { label: '空气质量指数', type: 'number' },
	presence: { label: '人体存在', type: 'boolean' },
	distance: { label: '人体距离', type: 'number', unit: 'cm' }
}

async function syncAirData(system) {
	if (!system.bemfa_topic) return { added: false }
	const topic = system.bemfa_topic + 'data'
	const cursor = Number(system.air_last_unix) || 0

	let latest = null
	try {
		latest = await getLatestMessage(topic, 1)
	} catch (error) {
		return { added: false }
	}
	if (!latest || !(latest.unix > cursor)) return { added: false }

	let parsed = null
	try {
		parsed = JSON.parse(String(latest.msg || '').replace(/#+$/, '').trim())
	} catch (error) {
		parsed = null
	}
	if (!parsed || typeof parsed !== 'object') {
		await db.collection('systems').doc(system._id).update({ data: { air_last_unix: latest.unix } })
		return { added: false }
	}

	const fanOn = typeof parsed.fan_on === 'boolean' ? parsed.fan_on : undefined
	const updates = []
	Object.keys(DEVICE_SENSOR_META).forEach((key) => {
		const raw = parsed[key]
		if (raw === undefined) return
		let value
		if (key === 'water_level' || key === 'air_level') {
			const num = Number(raw)
			if (!Number.isFinite(num)) return
			value = Math.max(0, Math.min(100, Math.round(num)))
		} else if (key === 'distance') {
			const num = Number(raw)
			if (!Number.isFinite(num)) return
			value = Math.max(0, Math.min(1000, Math.round(num)))
		} else {
			value = raw === true || raw === 1 || raw === '1' || raw === 'true' || raw === 'on'
		}
		updates.push({ key, value, meta: DEVICE_SENSOR_META[key] })
	})
	if (updates.length === 0) {
		const only = { air_last_unix: latest.unix }
		if (fanOn !== undefined) only.fan_on = fanOn
		await db.collection('systems').doc(system._id).update({ data: only })
		return { added: false, fanOn }
	}

	let sensors = Array.isArray(system.sensors) ? system.sensors.slice() : []
	let added = false
	// 清理历史遗留的「风扇状态 / 水浸 / 看护状态」传感器，老系统不用重建
	const beforeCount = sensors.length
	const hiddenSensor = (sensor) => {
		if (!sensor) return false
		if (sensor.key === 'fan_state' || sensor.key === 'water') return true
		if (sensor.key === 'posture' || sensor.key === 'care_status') return true
		return String(sensor.label || '').indexOf('看护') >= 0
	}
	sensors = sensors.filter((sensor) => !hiddenSensor(sensor))
	let cleaned = sensors.length !== beforeCount

	// 顺带清理「看护」控制项
	let controls = Array.isArray(system.controls) ? system.controls.slice() : []
	const beforeControls = controls.length
	controls = controls.filter((control) => {
		if (!control) return false
		if (String(control.label || '').indexOf('看护') >= 0) return false
		return control.key !== 'care' && control.key !== 'posture'
	})
	const controlsCleaned = controls.length !== beforeControls
	if (controlsCleaned) cleaned = true
	updates.forEach((item) => {
		if (sensors.some((sensor) => sensor && sensor.key === item.key)) return
		sensors.push({ key: item.key, label: item.meta.label, unit: item.meta.unit || '', type: item.meta.type })
		added = true
	})



	await Promise.all(updates.map((item) =>
		db.collection('sensor_data').doc(system._id + '__' + item.key).set({
			data: {
				_openid: system._openid,
				system_id: system._id,
				key: item.key,
				value: item.value,
				unit: item.meta.unit || '',
				online: true,
				updated_at: new Date(latest.unix * 1000)
			}
		})
	))

	// 保留最近 60 个趋势点：{t, a: 空气质量指数, w: 水位}
	const point = { t: latest.unix }
	updates.forEach((item) => {
		if (item.key === 'air_level') point.a = item.value
		if (item.key === 'water_level') point.w = item.value
	})
	let history = Array.isArray(system.sensor_history) ? system.sensor_history.slice(-59) : []
	if ((point.a !== undefined || point.w !== undefined) &&
		(!history.length || history[history.length - 1].t !== point.t)) {
		history.push(point)
	}

	const update = { air_last_unix: latest.unix }
	if (added || cleaned) update.sensors = sensors
	if (controlsCleaned) update.controls = controls
	if (history.length) update.sensor_history = history
	if (fanOn !== undefined) update.fan_on = fanOn
	await db.collection('systems').doc(system._id).update({ data: update })

	return {
		added,
		cleaned,
		fanOn,
		values: updates.reduce((acc, item) => {
			acc[item.key] = item.value
			return acc
		}, {}),
		at: latest.unix
	}
}

// 同步 DHT11 / MQ-2 环境数据（独立主题，避开 128 字节限制）
const ENV_SENSOR_META = {
	t: { key: 'temperature', label: '温度', type: 'number', unit: '°C', min: -20, max: 80 },
	h: { key: 'humidity', label: '湿度', type: 'number', unit: '%', min: 0, max: 100 },
	s: { key: 'smoke', label: '烟雾', type: 'number', unit: '', min: 0, max: 100 },
	a: { key: 'smoke_alarm', label: '烟雾报警', type: 'boolean' }
}

async function syncEnvData(system) {
	if (!system.bemfa_topic) return { added: false }
	const topic = system.bemfa_topic + 'env'
	const cursor = Number(system.env_last_unix) || 0

	let latest = null
	try {
		latest = await getLatestMessage(topic, 1)
	} catch (error) {
		return { added: false }
	}
	if (!latest || !(latest.unix > cursor)) return { added: false }

	let parsed = null
	try {
		parsed = JSON.parse(String(latest.msg || '').replace(/#+$/, '').trim())
	} catch (error) {
		parsed = null
	}
	if (!parsed || typeof parsed !== 'object') {
		await db.collection('systems').doc(system._id).update({ data: { env_last_unix: latest.unix } })
		return { added: false }
	}

	const updates = []
	Object.keys(ENV_SENSOR_META).forEach((shortKey) => {
		const raw = parsed[shortKey]
		if (raw === undefined) return
		const meta = ENV_SENSOR_META[shortKey]
		let value
		if (meta.type === 'boolean') {
			value = raw === true || raw === 1 || raw === '1' || raw === 'true' || raw === 'on'
		} else {
			const num = Number(raw)
			if (!Number.isFinite(num)) return
			value = Math.max(meta.min, Math.min(meta.max, Math.round(num)))
		}
		updates.push({ key: meta.key, value, meta })
	})
	if (updates.length === 0) {
		await db.collection('systems').doc(system._id).update({ data: { env_last_unix: latest.unix } })
		return { added: false }
	}

	let sensors = Array.isArray(system.sensors) ? system.sensors.slice() : []
	let added = false
	updates.forEach((item) => {
		if (sensors.some((sensor) => sensor && sensor.key === item.key)) return
		sensors.push({ key: item.key, label: item.meta.label, unit: item.meta.unit || '', type: item.meta.type })
		added = true
	})

	await Promise.all(updates.map((item) =>
		db.collection('sensor_data').doc(system._id + '__' + item.key).set({
			data: {
				_openid: system._openid,
				system_id: system._id,
				key: item.key,
				value: item.value,
				unit: item.meta.unit || '',
				online: true,
				updated_at: new Date(latest.unix * 1000)
			}
		})
	))

	const update = { env_last_unix: latest.unix }
	if (added) update.sensors = sensors
	await db.collection('systems').doc(system._id).update({ data: update })

	return {
		added,
		values: updates.reduce((acc, item) => {
			acc[item.key] = item.value
			return acc
		}, {}),
		at: latest.unix
	}
}

// 同步声光报警事件：设备每次报警发一条 {count, source}，这里写成 alerts 记录
async function syncAlarmEvents(system) {
	if (!system.bemfa_topic) return 0
	const topic = system.bemfa_topic + 'event'
	const cursor = Number(system.event_last_unix) || 0

	let latest = null
	try {
		latest = await getLatestMessage(topic, 1)
	} catch (error) {
		return 0
	}
	if (!latest || !(latest.unix > cursor)) return 0

	let parsed = null
	try {
		parsed = JSON.parse(String(latest.msg || '').replace(/#+$/, '').trim())
	} catch (error) {
		parsed = null
	}

	const count = parsed && Number(parsed.count) > 0 ? Math.floor(Number(parsed.count)) : 0
	const rawSource = parsed && parsed.source ? String(parsed.source) : 'remote'
	const source = rawSource === 'flame' ? '火焰'
		: rawSource === 'water' ? '积水'
		: rawSource === 'air' ? '空气'
		: rawSource === 'manual' ? '手动'
		: rawSource === 'demo' ? '演示'
		: '远程'
	// 火焰/积水 = Ⅰ级紧急；空气/手动/远程 = Ⅱ级较高
	const level = (rawSource === 'flame' || rawSource === 'water') ? 'critical' : 'warn'
	const levelText = level === 'critical' ? 'Ⅰ级警告' : 'Ⅱ级警告'
	const message = levelText + ' · 声光报警 第 ' + (count || '?') + ' 次（' + source + '）'

	await db.collection('alerts').add({
		data: {
			_openid: system._openid,
			system_id: system._id,
			type: 'alarm',
			level,
			message,
			count: count || 0,
			source: parsed && parsed.source ? String(parsed.source).slice(0, 20) : 'remote',
			posture: '',
			acked: false,
			created_at: new Date(latest.unix * 1000)
		}
	})
	await db.collection('systems').doc(system._id).update({ data: { event_last_unix: latest.unix } })
	return 1
}

// 把小程序的控制指令发到 `${数据主题}cmd`，设备订阅这个主题执行
async function sendCommand(system, event) {
	if (!system.bemfa_topic) {
		return { ok: false, code: 'NO_TOPIC', error: '这个系统还没有配置巴法云主题' }
	}
	const key = String(event.controlKey || '')
	const control = (system.controls || []).find((item) => item && item.key === key)
	if (!control) return { ok: false, code: 'UNKNOWN_CONTROL', error: '控制项不存在：' + key }

	let value = event.value
	if (control.type === 'switch') {
		value = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
	} else if (control.type === 'slider') {
		const max = Number(control.max) > 0 ? Number(control.max) : 100
		const num = Number(value)
		value = isFinite(num) ? Math.max(0, Math.min(max, Math.round(num))) : 0
	} else {
		value = 'trigger'
	}

	const systemType = Number(system.bemfa_type) === 3 ? 3 : 1
	// alarm 走 MQTT 专主题（ESP32 固件用 MQTT 订阅）；其余控制仍按设备主题的类型发
	const isAlarm = control.key === 'alarm'
	const fanKeys = ['fan', 'exhaust', '排风', '风扇']
	const isFan = fanKeys.indexOf(control.key) >= 0 || fanKeys.indexOf(control.label) >= 0
	const cmdTopic = system.bemfa_topic + (isAlarm ? 'alarm' : (isFan ? 'ctrl' : 'cmd'))
	const cmdType = (isAlarm || isFan) ? 1 : systemType
	// 不管控制项 key 叫什么，风扇统一发 cmd=fan，固件只认这一种
	const cmdKey = isFan ? 'fan' : control.key
	const msg = JSON.stringify({ cmd: cmdKey, type: control.type, value })

	let result = await publishMessage(cmdTopic, cmdType, msg)
	// 命令主题可能还没建过：自动建一个再重发
	if (result.code === 40004) {
		await createTopic(cmdTopic, cmdType)
		result = await publishMessage(cmdTopic, cmdType, msg)
	}
	if (result.code !== 0) {
		return { ok: false, code: 'PUBLISH_FAILED', error: result.message || result.msg || '发布失败' }
	}
	return { ok: true, topic: cmdTopic, cmd: { key: control.key, type: control.type, value } }
}

// ==================== 混合自主闭环：本地规则负责动作，DeepSeek 负责字幕/表情 ====================
const LLM_BASE_URL = String(process.env.LLM_BASE_URL || 'https://api.deepseek.com/v1').replace(/\/+$/, '')
const LLM_API_KEY = String(process.env.LLM_API_KEY || '')   /* 只能在云函数环境变量里配置，不要把 Key 写进仓库 */
const LLM_MODEL = String(process.env.LLM_MODEL || 'deepseek-chat')

function autopilotModeOf(snap) {
	if (snap.flame === true || snap.air_quality === true) return 'critical'
	const air = Number(snap.air_level || 0)
	if (air >= 60) return 'air'
	const temp = Number(snap.temperature || 0)
	if (temp >= 30) return 'hot'
	if (snap.presence !== true) return 'idle'
	return 'normal'
}

const MODE_FALLBACK = {
	critical: { emotion: 'surprised', text: '检测到异常，请立即检查' },
	air: { emotion: 'confused', text: '空气变差，已开启排风' },
	hot: { emotion: 'tired', text: '温度偏高，已开启排风' },
	idle: { emotion: 'sleepy', text: '无人，待机中' },
	normal: { emotion: 'happy', text: '环境正常' }
}

async function callAutopilotLLM(snap, mode) {
	const body = JSON.stringify({
		model: LLM_MODEL,
		temperature: 0.2,
		max_tokens: 120,
		stream: false,
		messages: [
			{
				role: 'system',
				content: [
					'你是威尔尼斯实验室监测设备的自主策略 AI。',
					'根据传感器读数，输出一句给 OLED 显示的中文字幕和一个屏幕表情。',
					'只输出 JSON：{"emotion":"happy","text":"环境正常"}',
					'emotion 只能是 happy/neutral/sad/angry/surprised/sleepy/love/thinking/confused/cool/silly 之一。',
					'text 不超过 20 个汉字，不要解释，不要 markdown。'
				].join('\n')
			},
			{ role: 'user', content: '状态：' + mode + '\n传感器：' + JSON.stringify(snap) }
		]
	})
	const res = await requestJson(LLM_BASE_URL + '/chat/completions', {
		method: 'POST',
		headers: { Authorization: 'Bearer ' + LLM_API_KEY },
		body
	})
	if (!res || res.status < 200 || res.status >= 300) return null
	let parsed = null
	try { parsed = JSON.parse(res.body) } catch (e) { return null }
	const answer = parsed && parsed.choices && parsed.choices[0] && parsed.choices[0].message
		&& parsed.choices[0].message.content
	if (!answer) return null
	const raw = String(answer).trim().replace(/^```[a-zA-Z]*\s*/, '').replace(/\s*```$/, '')
	try {
		const obj = JSON.parse(raw)
		if (obj && obj.emotion && obj.text) {
			return { emotion: String(obj.emotion), text: String(obj.text).slice(0, 40) }
		}
	} catch (e) { /* fallback */ }
	return null
}

async function publishCtrl(system, payload) {
	const topic = system.bemfa_topic + 'ctrl'
	const msg = JSON.stringify(payload)
	let result = await publishMessage(topic, 1, msg)
	if (result.code === 40004) {
		await createTopic(topic, 1)
		result = await publishMessage(topic, 1, msg)
	}
	return result.code === 0
}

async function maybeAutopilotAI(system) {
	if (!system || !system.bemfa_topic || system.autopilot_enabled === false) return null
	const res = await db.collection('sensor_data').where({ system_id: system._id }).limit(50).get()
	const rows = (res && res.data) || []
	if (!rows.length) return null
	const snap = {}
	rows.forEach((row) => { if (row && row.key) snap[row.key] = row.value })
	const mode = autopilotModeOf(snap)
	const previous = system.autopilot_mode || ''
	if (previous === mode) return { mode, changed: false }
	const lastAt = system.autopilot_ai_at ? new Date(system.autopilot_ai_at).getTime() : 0
	const critical = mode === 'critical'
	if (!critical && lastAt && Date.now() - lastAt < 5 * 60 * 1000) return { mode, changed: true, throttled: true }

	let decision = null
	try {
		decision = await callAutopilotLLM(snap, mode)
	} catch (error) {
		console.warn('[bemfa] autopilot LLM failed', error && error.message)
	}
	const fallback = MODE_FALLBACK[mode] || MODE_FALLBACK.normal
	const output = decision || fallback
	const ok1 = await publishCtrl(system, { cmd: 'emotion', value: output.emotion })
	const ok2 = await publishCtrl(system, { cmd: 'text', value: output.text })
	await db.collection('systems').doc(system._id).update({
		data: {
			autopilot_mode: mode,
			autopilot_ai_at: db.serverDate(),
			autopilot_text: output.text
		}
	})
	console.info('[bemfa] autopilot', JSON.stringify({ systemId: system._id, mode, output, ok1, ok2 }))
	return { mode, changed: true, output }
}

async function sendDemo(system) {
	if (!system.bemfa_topic) {
		return { ok: false, code: 'NO_TOPIC', error: '这个系统还没有配置巴法云主题' }
	}
	const topic = system.bemfa_topic + 'ctrl'
	const msg = JSON.stringify({ cmd: 'demo' })
	let result = await publishMessage(topic, 1, msg)
	if (result.code === 40004) {
		await createTopic(topic, 1)
		result = await publishMessage(topic, 1, msg)
	}
	if (result.code !== 0) {
		return { ok: false, code: 'PUBLISH_FAILED', error: result.message || result.msg || '发布失败' }
	}
	return { ok: true, topic }
}

const DEVICE_COMMANDS = {
	emotion: '屏幕表情：happy/neutral/sad/angry/surprised/sleepy/love/thinking/cool/confused/silly',
	text: '屏幕文字：显示在 OLED 字幕带上',
	message: '同 text',
	volume: '音量 0~100',
	demo: '播放设备预录语音',
	relay1: '第一路继电器 on/off',
	relay2: '第二路继电器 on/off',
	relay3: '第三路继电器 on/off',
	relay4: '第四路继电器 on/off',
	relay_all: '一键全关四路（声学桥播「全部关闭」）on/off',
	fan: '顶部排风扇 true/false',
	alarm: '声光报警 true/false',
	auto_voice: '预录状态语音 0~4',
	gimbal: '云台方向/长按点动'
}

async function sendDeviceCommand(system, event) {
	if (!system.bemfa_topic) {
		return { ok: false, code: 'NO_TOPIC', error: '这个系统还没有配置巴法云主题' }
	}
	const key = String(event.key || '').trim()
	if (!DEVICE_COMMANDS[key]) {
		return { ok: false, code: 'UNKNOWN_COMMAND', error: '不支持的命令：' + key }
	}
	const value = String(event.value === undefined || event.value === null ? '' : event.value).slice(0, 40)
	const topic = system.bemfa_topic + 'ctrl'
	const msg = JSON.stringify({ cmd: key, value })
	let result = await publishMessage(topic, 1, msg)
	if (result.code === 40004) {
		await createTopic(topic, 1)
		result = await publishMessage(topic, 1, msg)
	}
	if (result.code !== 0) {
		return { ok: false, code: 'PUBLISH_FAILED', error: result.message || result.msg || '发布失败' }
	}
	return { ok: true, topic, key, value }
}

exports.main = async (event) => {
	const { OPENID } = cloud.getWXContext()
	// 定时触发器没有用户身份，用 event.Type === 'Timer' 区分
	const isTimer = !!(event && (event.Type === 'Timer' || event.TriggerName || event.triggerName))
	if (!OPENID && !isTimer) return { ok: false, code: 'NO_IDENTITY', error: '请在小程序内调用' }
	if (!UID) return { ok: false, code: 'NO_UID', error: '云函数没有配置 BEMFA_UID（巴法云用户私钥）' }

	const action = (event && event.action) || 'sync'
	try {
		// 定时同步：不需要用户身份，扫全表里配了主题的系统
		if (isTimer) {
			const res = await db.collection('systems').where({ bemfa_topic: _.neq('') }).limit(100).get()
			const systems = (res && res.data) || []
			const results = []
			for (const system of systems) {
				if (!system.bemfa_topic) continue
				try {
					const one = await syncSystem(system)
					const events = await syncAlarmEvents(system)
					const air = await syncAirData(system)
					const env = await syncEnvData(system)
					const auto = await maybeAutopilotAI(system)
					results.push(Object.assign({ systemId: system._id }, one, { events, air, env, auto }))
				} catch (error) {
					results.push({ systemId: system._id, ok: false, error: error && error.message })
				}
			}
			console.info('[bemfa] timer sync', JSON.stringify({ count: results.length }))
			return { ok: true, timer: true, count: results.length, results }
		}

		if (action === 'command') {
			if (!event.systemId) return { ok: false, code: 'BAD_REQUEST', error: '缺少 systemId' }
			const system = await getOwnedSystem(event.systemId, OPENID)
			return await sendCommand(system, event)
		}

		if (action === 'demo') {
			if (!event.systemId) return { ok: false, code: 'BAD_REQUEST', error: '缺少 systemId' }
			const system = await getOwnedSystem(event.systemId, OPENID)
			return await sendDemo(system)
		}

		if (action === 'deviceCommand') {
			if (!event.systemId) return { ok: false, code: 'BAD_REQUEST', error: '缺少 systemId' }
			const system = await getOwnedSystem(event.systemId, OPENID)
			return await sendDeviceCommand(system, event)
		}

		if (action === 'commandShared') {
			const code = String(event.code || '').trim().toUpperCase()
			if (!/^[A-Z2-9]{6}$/.test(code)) {
				return { ok: false, code: 'BAD_REQUEST', error: '分享码格式不对' }
			}
			const res = await db.collection('systems').where({ share_code: code }).limit(1).get()
			const system = (res && res.data && res.data[0]) || null
			if (!system) return { ok: false, code: 'SHARE_NOT_FOUND', error: '分享码无效或已关闭' }
			if (system.share_mode !== 'control') return { ok: false, code: 'FORBIDDEN', error: '这个分享是只读的' }
			return await sendCommand(system, event)
		}

		if (action === 'camera') {
			if (!event.systemId) return { ok: false, code: 'BAD_REQUEST', error: '缺少 systemId' }
			const system = await getOwnedSystem(event.systemId, OPENID)
			return await syncCamera(system)
		}

		if (action === 'sync') {
			if (event.systemId) {
				const system = await getOwnedSystem(event.systemId, OPENID)
				const result = await syncSystem(system)
				const events = await syncAlarmEvents(system)
				const air = await syncAirData(system)
				const env = await syncEnvData(system)
				return Object.assign(result, { events, air, env })
			}
			// 不传 systemId 时同步当前用户所有配了主题的系统
			const res = await db.collection('systems').where({ _openid: OPENID }).limit(20).get()
			const systems = (res && res.data) || []
			const results = []
			for (const system of systems) {
				if (!system.bemfa_topic) continue
				try {
					const one = await syncSystem(system)
					const events = await syncAlarmEvents(system)
					const air = await syncAirData(system)
					const env = await syncEnvData(system)
					results.push(Object.assign({ systemId: system._id }, one, { events, air, env }))
				} catch (error) {
					results.push({ systemId: system._id, ok: false, error: error && error.message })
				}
			}
			return { ok: true, results }
		}
		return { ok: false, code: 'BAD_ACTION', error: '未知操作：' + String(action) }
	} catch (error) {
		console.error('[bemfa] failed', action, error)
		return { ok: false, code: 'INTERNAL', error: (error && error.message) || '同步失败' }
	}
}
