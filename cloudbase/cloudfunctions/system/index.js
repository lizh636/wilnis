/**
 * 云函数 system
 *
 * 所有「写」操作都集中在这里，客户端只读数据库：
 *   whoami  —— 校验云环境是否可用，顺便拿到 openid
 *   create  —— 创建系统（access_key 在服务端用 crypto 生成）
 *   remove  —— 删除系统，并级联清理 sensor_data / control_log
 *   control —— 记录一次控制指令，等待设备拉取
 */
const cloud = require('wx-server-sdk')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const crypto = require('crypto')

const db = cloud.database()
const _ = db.command

const SENSOR_TYPES = ['number', 'boolean', 'string']
const CONTROL_TYPES = ['switch', 'slider', 'button']
const MAX_SENSORS = 40
const MAX_CONTROLS = 40

// 三个集合由云函数在首次调用时自动创建，省去在控制台手点。
// createCollection 对已存在的集合会报错，忽略即可。
const COLLECTIONS = ['systems', 'sensor_data', 'control_log', 'alerts']
let collectionsChecked = false

async function ensureCollections() {
	if (collectionsChecked) return
	collectionsChecked = true
	// 并行创建，减少首次调用耗时（system 默认超时只有 3 秒）
	await Promise.all(COLLECTIONS.map(async (name) => {
		try {
			await db.createCollection(name)
			console.info('[system] collection created', name)
		} catch (error) {
			const message = String((error && error.message) || '')
			if (!/exist|已存在/i.test(message)) {
				console.warn('[system] createCollection failed', name, message)
			}
		}
	}))
}

const KEY_RE = /^[a-z0-9_]{1,32}$/

function fail(code, error) {
	return { ok: false, code, error }
}

function appError(code, message) {
	const error = new Error(message)
	error.code = code
	return error
}

function text(value, max) {
	return String(value === null || value === undefined ? '' : value).trim().slice(0, max)
}

function normalizeKey(raw, prefix, index, used) {
	let key = String(raw || '')
		.trim()
		.toLowerCase()
		.replace(/[^a-z0-9_]+/g, '_')
		.replace(/^_+|_+$/g, '')
		.slice(0, 32)
	if (!key) key = prefix + '_' + (index + 1)
	let unique = key
	let suffix = 2
	while (used[unique]) {
		unique = key + '_' + suffix
		suffix += 1
	}
	used[unique] = true
	return KEY_RE.test(unique) ? unique : prefix + '_' + (index + 1)
}

function normalizeSensors(input) {
	const used = Object.create(null)
	return (Array.isArray(input) ? input : [])
		.slice(0, MAX_SENSORS)
		.filter((item) => item && (item.key || item.label))
		.map((item, index) => ({
			key: normalizeKey(item.key || item.label, 'sensor', index, used),
			label: text(item.label || item.key, 40),
			unit: text(item.unit, 16),
			type: SENSOR_TYPES.indexOf(item.type) >= 0 ? item.type : 'number'
		}))
}

function normalizeControls(input) {
	const used = Object.create(null)
	return (Array.isArray(input) ? input : [])
		.slice(0, MAX_CONTROLS)
		.filter((item) => item && (item.key || item.label))
		.map((item, index) => {
			const type = CONTROL_TYPES.indexOf(item.type) >= 0 ? item.type : 'switch'
			const control = {
				key: normalizeKey(item.key || item.label, 'ctrl', index, used),
				label: text(item.label || item.key, 40),
				type
			}
			if (type === 'slider') {
				const max = Number(item.max)
				control.max = isFinite(max) && max > 0 ? Math.min(Math.round(max), 1000) : 100
			}
			return control
		})
}

function newAccessKey() {
	return 'wk_' + crypto.randomBytes(12).toString('hex')
}

// 校验目标系统属于当前用户
async function requireOwnedSystem(systemId, openid) {
	if (!systemId) throw appError('BAD_REQUEST', '缺少 systemId')
	let doc
	try {
		const res = await db.collection('systems').doc(String(systemId)).get()
		doc = res && res.data
	} catch (error) {
		throw appError('NOT_FOUND', '系统不存在或已被删除')
	}
	if (!doc) throw appError('NOT_FOUND', '系统不存在或已被删除')
	if (doc._openid !== openid) throw appError('FORBIDDEN', '没有权限操作这个系统')
	return doc
}

async function createSystem(openid, payload) {
	const name = text(payload.name, 40)
	if (!name) return fail('INVALID_NAME', '请填写系统名称')

	const sensors = normalizeSensors(payload.sensors)
	const controls = normalizeControls(payload.controls)
	if (sensors.length === 0 && controls.length === 0) {
		return fail('EMPTY_PAYLOAD', '至少要有一个传感器或控制项')
	}

	const doc = {
		_openid: openid,
		name,
		description: text(payload.description, 200),
		chip: text(payload.chip, 40) || 'unknown',
		access_key: newAccessKey(),
		sensors,
		controls,
		code_file_path: text(payload.code_file_path, 120),
		created_at: db.serverDate(),
		last_report_at: null,
		bemfa_topic: '',
		bemfa_type: 1,
		bemfa_last_unix: 0,
		event_last_unix: 0,
		air_last_unix: 0,
		env_last_unix: 0,
		camera_topic: '',
		camera_type: 1,
		camera_url: '',
		camera_text: '',
		camera_at: null
	}

	// 创建时也可以直接带巴法云主题
	const topic = text(payload.bemfa_topic, 64)
	if (topic) {
		if (!/^[A-Za-z0-9]{1,64}$/.test(topic)) {
			return fail('INVALID_TOPIC', '巴法云主题只能包含字母和数字')
		}
		doc.bemfa_topic = topic
	}

	// 摄像头主题单独配置
	const cameraTopic = text(payload.camera_topic, 64)
	if (cameraTopic) {
		if (!/^[A-Za-z0-9]{1,64}$/.test(cameraTopic)) {
			return fail('INVALID_TOPIC', '摄像头主题只能包含字母和数字')
		}
		doc.camera_topic = cameraTopic
		doc.camera_type = Number(payload.camera_type) === 3 ? 3 : 1
	}

	const res = await db.collection('systems').add({ data: doc })
	// 回读一次，把 created_at 换成真实时间（serverDate 在返回值里只是个占位指令）
	const created = await db.collection('systems').doc(res._id).get()
	return { ok: true, system: created.data }
}

async function removeSystem(openid, systemId) {
	await requireOwnedSystem(systemId, openid)

	// 先清理子表，避免留下孤儿数据（孤儿 sensor_data 会影响首页在线判断）
	const sensor = await db.collection('sensor_data').where({ system_id: String(systemId) }).remove()
	const logs = await db.collection('control_log').where({ system_id: String(systemId) }).remove()
	const alerts = await db.collection('alerts').where({ system_id: String(systemId) }).remove()
	await db.collection('systems').doc(String(systemId)).remove()

	return {
		ok: true,
		removed: {
			sensors: (sensor && sensor.stats && sensor.stats.removed) || 0,
			logs: (logs && logs.stats && logs.stats.removed) || 0,
			alerts: (alerts && alerts.stats && alerts.stats.removed) || 0
		}
	}
}

async function sendControl(openid, event) {
	const system = await requireOwnedSystem(event.systemId, openid)
	const controlKey = String(event.controlKey || '')
	const control = (system.controls || []).find((item) => item && item.key === controlKey)
	if (!control) return fail('UNKNOWN_CONTROL', '控制项不存在：' + controlKey)

	const input = event.command && typeof event.command === 'object' ? event.command : {}
	let value = input.value

	if (control.type === 'switch') {
		value = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
	} else if (control.type === 'slider') {
		const max = Number(control.max) > 0 ? Number(control.max) : 100
		const num = Number(value)
		if (!isFinite(num)) return fail('INVALID_VALUE', '滑条取值必须是数字')
		value = Math.max(0, Math.min(max, Math.round(num)))
	} else {
		value = 'trigger'
	}

	await db.collection('control_log').add({
		data: {
			_openid: openid,
			system_id: String(event.systemId),
			control_key: control.key,
			command: JSON.stringify({ type: control.type, value }),
			delivered: false,
			created_at: db.serverDate()
		}
	})

	return { ok: true, control: { key: control.key, type: control.type, value } }
}

// 家属在小程序里确认一条告警
async function ackAlert(openid, alertId) {
	if (!alertId) throw appError('BAD_REQUEST', '缺少 alertId')

	let alert
	try {
		const res = await db.collection('alerts').doc(String(alertId)).get()
		alert = res && res.data
	} catch (error) {
		throw appError('NOT_FOUND', '告警不存在或已被删除')
	}
	if (!alert) throw appError('NOT_FOUND', '告警不存在或已被删除')
	if (alert._openid !== openid) throw appError('FORBIDDEN', '没有权限处理这条告警')

	await db.collection('alerts').doc(String(alertId)).update({
		data: { acked: true, acked_at: db.serverDate() }
	})

	// 系统上只标记“是否还有未处理告警”，避免确认旧告警后把新告警也当成已处理
	const open = await db.collection('alerts')
		.where({ system_id: alert.system_id, acked: false })
		.limit(1)
		.get()
	if (!open.data || open.data.length === 0) {
		try {
			await db.collection('systems').doc(alert.system_id).update({
				data: { last_alert_acked: true }
			})
		} catch (error) {
			// 系统可能已被删除，忽略
		}
	}

	return { ok: true }
}

// 配置摄像头主题：与传感器数据源分开
async function setCamera(openid, event) {
	await requireOwnedSystem(event.systemId, openid)
	const topic = String(event.topic || '').trim()
	if (topic && !/^[A-Za-z0-9]{1,64}$/.test(topic)) {
		return fail('INVALID_TOPIC', '摄像头主题只能包含字母和数字，最长 64 位')
	}
	const type = Number(event.type) === 3 ? 3 : 1

	await db.collection('systems').doc(String(event.systemId)).update({
		data: {
			camera_topic: topic,
			camera_type: type,
			camera_url: '',
			camera_text: '',
			camera_at: null
		}
	})

	return { ok: true, topic, type }
}

// 配置数据源：巴法云主题（topic 只允许字母数字，type 1=MQTT 3=TCP）
async function setSource(openid, event) {
	await requireOwnedSystem(event.systemId, openid)
	const topic = String(event.topic || '').trim()
	if (topic && !/^[A-Za-z0-9]{1,64}$/.test(topic)) {
		return fail('INVALID_TOPIC', '巴法云主题只能包含字母和数字，最长 64 位')
	}
	const type = Number(event.type) === 3 ? 3 : 1

	await db.collection('systems').doc(String(event.systemId)).update({
		data: {
			bemfa_topic: topic,
			bemfa_type: type,
			// 换主题时重置游标，避免把新主题的历史消息当成旧数据
			bemfa_last_unix: 0
		}
	})

	return { ok: true, topic, type }
}

function tsOf(value) {
	if (!value) return 0
	if (value instanceof Date) return value.getTime()
	const date = new Date(value)
	return isNaN(date.getTime()) ? 0 : date.getTime()
}

const SHARE_ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'

function randomShareCode() {
	let code = ''
	for (let i = 0; i < 6; i++) {
		code += SHARE_ALPHABET[Math.floor(Math.random() * SHARE_ALPHABET.length)]
	}
	return code
}

async function findSharedSystem(code) {
	const normalized = String(code || '').trim().toUpperCase()
	if (!/^[A-Z2-9]{6}$/.test(normalized)) return null
	const res = await db.collection('systems').where({ share_code: normalized }).limit(1).get()
	return (res.data && res.data[0]) || null
}

// 生成分享码（owner）：对方在首页输入后可以查看/控制
async function createShare(openid, event) {
	const system = await requireOwnedSystem(event.systemId, openid)
	const mode = event.mode === 'view' ? 'view' : 'control'
	let code = randomShareCode()
	for (let i = 0; i < 5; i++) {
		const exists = await db.collection('systems').where({ share_code: code }).limit(1).get()
		if (!exists.data || exists.data.length === 0) break
		code = randomShareCode()
	}
	await db.collection('systems').doc(system._id).update({
		data: { share_code: code, share_mode: mode, share_updated_at: db.serverDate() }
	})
	return { ok: true, code, mode }
}

async function disableShare(openid, event) {
	await requireOwnedSystem(event.systemId, openid)
	await db.collection('systems').doc(String(event.systemId)).update({
		data: { share_code: '', share_mode: '', share_updated_at: db.serverDate() }
	})
	return { ok: true }
}

// 访客按分享码读取系统概况 + 最新传感器 + 告警（不返回密钥/主题）
async function getShared(event) {
	const system = await findSharedSystem(event.code)
	if (!system) return fail('SHARE_NOT_FOUND', '分享码无效或已关闭')

	const [sensorRes, alertRes] = await Promise.all([
		db.collection('sensor_data').where({ system_id: system._id }).limit(50).get(),
		db.collection('alerts').where({ system_id: system._id }).limit(30).get()
	])

	const sensors = (sensorRes.data || []).map((row) => ({
		key: row.key,
		value: row.value,
		unit: row.unit || '',
		online: row.online !== false,
		updated_at: row.updated_at || null
	}))
	const alerts = (alertRes.data || [])
		.map((row) => ({
			type: row.type,
			level: row.level,
			message: row.message,
			count: row.count || 0,
			source: row.source || '',
			acked: !!row.acked,
			created_at: row.created_at || null
		}))
		.sort((a, b) => tsOf(b.created_at) - tsOf(a.created_at))
		.slice(0, 10)

	return {
		ok: true,
		system: {
			name: system.name || '',
			description: system.description || '',
			chip: system.chip || '',
			sensors: system.sensors || [],
			controls: system.controls || [],
			share_mode: system.share_mode || 'view',
			last_report_at: system.last_report_at || null
		},
		sensors,
		alerts
	}
}

// 访客按分享码控制（只允许 control 模式），日志记在 owner 名下并留访客身份
async function controlShared(openid, event) {
	const system = await findSharedSystem(event.code)
	if (!system) return fail('SHARE_NOT_FOUND', '分享码无效或已关闭')
	if (system.share_mode !== 'control') return fail('FORBIDDEN', '这个分享是只读的，不能控制')

	const controlKey = String(event.controlKey || '')
	const control = (system.controls || []).find((item) => item && item.key === controlKey)
	if (!control) return fail('UNKNOWN_CONTROL', '控制项不存在：' + controlKey)

	const input = event.command && typeof event.command === 'object' ? event.command : {}
	let value = input.value
	if (control.type === 'switch') {
		value = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
	} else if (control.type === 'slider') {
		const max = Number(control.max) > 0 ? Number(control.max) : 100
		const num = Number(value)
		if (!isFinite(num)) return fail('INVALID_VALUE', '滑条取值必须是数字')
		value = Math.max(0, Math.min(max, Math.round(num)))
	} else {
		value = 'trigger'
	}

	await db.collection('control_log').add({
		data: {
			_openid: system._openid,
			actor_openid: openid,
			system_id: system._id,
			control_key: control.key,
			command: JSON.stringify({ type: control.type, value }),
			delivered: false,
			created_at: db.serverDate()
		}
	})

	return { ok: true, control: { key: control.key, type: control.type, value } }
}

exports.main = async (event) => {
	const { OPENID } = cloud.getWXContext()
	if (!OPENID) return fail('NO_IDENTITY', '没有拿到用户身份，请在小程序内调用')

	// 第一次调用时把集合建好，避免首页因为 collection not exists 报错
	try {
		await ensureCollections()
	} catch (error) {
		console.warn('[system] ensureCollections failed', error && error.message)
	}

	const action = event && event.action
	try {
		switch (action) {
			case 'whoami':
				return { ok: true, openid: OPENID }
			case 'create':
				return await createSystem(OPENID, event.payload || {})
			case 'remove':
				return await removeSystem(OPENID, event.systemId)
			case 'control':
				return await sendControl(OPENID, event)
			case 'ackAlert':
				return await ackAlert(OPENID, event.alertId)
			case 'setSource':
				return await setSource(OPENID, event)
			case 'setCamera':
				return await setCamera(OPENID, event)
			case 'createShare':
				return await createShare(OPENID, event)
			case 'disableShare':
				return await disableShare(OPENID, event)
			case 'getShared':
				return await getShared(event)
			case 'controlShared':
				return await controlShared(OPENID, event)
			default:
				return fail('BAD_ACTION', '未知操作：' + String(action))
		}
	} catch (error) {
		console.error('[system] failed', action, error)
		return fail((error && error.code) || 'INTERNAL', (error && error.message) || '服务端错误')
	}
}

// 供本地单元测试使用
exports.__test__ = {
	normalizeSensors,
	normalizeControls,
	normalizeKey,
	newAccessKey
}
