import { ensureLogin } from './auth.js'
import { getCloud } from './cloud.js'

/**
 * 数据访问层（微信云开发）
 *
 * 读：直接查云数据库（权限规则限定「仅创建者可读」，见 cloudbase/README.md）。
 * 写：全部走云函数，因为 access_key 要服务端生成、删除要级联、指令要校验。
 *
 * 小程序端单次查询最多返回 20 条，所以列表接口在这里做了自动翻页。
 */

const PAGE_SIZE = 20
const MAX_PAGES = 10

const db = () => getCloud().database()

async function fetchAll(buildQuery) {
	const rows = []
	for (let page = 0; page < MAX_PAGES; page += 1) {
		const res = await buildQuery(page * PAGE_SIZE).get()
		const data = (res && res.data) || []
		rows.push(...data)
		if (data.length < PAGE_SIZE) break
	}
	return rows
}

function isNotFound(error) {
	const detail = String((error && (error.errMsg || error.message)) || '')
	// 没有权限的文档也当成“不存在”，避免把权限细节暴露给页面
	return /does not exist|not exist|not found|permission|权限|not authorized/i.test(detail)
}

function callSystem(data) {
	return wx.cloud.callFunction({ name: 'system', data }).then((res) => {
		const result = res && res.result
		if (!result || !result.ok) {
			const error = new Error((result && result.error) || '云函数调用失败')
			error.code = (result && result.code) || 'CALL_FAILED'
			throw error
		}
		return result
	})
}

// 数据库文档 -> 页面使用的系统对象（把 _id 统一成 id）
function toSystem(doc) {
	if (!doc) return null
	return {
		id: doc._id,
		name: doc.name || '',
		description: doc.description || '',
		chip: doc.chip || '',
		access_key: doc.access_key || '',
		sensors: Array.isArray(doc.sensors) ? doc.sensors : [],
		sensorHistory: Array.isArray(doc.sensor_history) ? doc.sensor_history : [],
		fanOn: doc.fan_on === true,
		controls: Array.isArray(doc.controls) ? doc.controls : [],
		code_file_path: doc.code_file_path || '',
		created_at: doc.created_at || null,
		last_report_at: doc.last_report_at || null,
		last_alert_at: doc.last_alert_at || null,
		last_alert_level: doc.last_alert_level || '',
		last_alert_acked: doc.last_alert_acked !== false,
		bemfa_topic: doc.bemfa_topic || '',
		bemfa_type: doc.bemfa_type || 1,
		bemfa_last_unix: doc.bemfa_last_unix || 0,
		camera_topic: doc.camera_topic || '',
		camera_type: doc.camera_type || 1,
		camera_url: doc.camera_url || '',
		camera_text: doc.camera_text || '',
		camera_at: doc.camera_at || null,
		share_code: doc.share_code || '',
		share_mode: doc.share_mode || ''
	}
}

// 当前用户的全部系统（新建的排前面）
export async function listSystems() {
	await ensureLogin()
	const rows = await fetchAll((skip) =>
		db().collection('systems').orderBy('created_at', 'desc').skip(skip).limit(PAGE_SIZE)
	)
	return rows.map(toSystem)
}

export async function getSystem(id) {
	await ensureLogin()
	if (!id) return null
	try {
		const res = await db().collection('systems').doc(id).get()
		return toSystem(res && res.data)
	} catch (error) {
		if (isNotFound(error)) return null
		throw error
	}
}

export async function createSystem(payload) {
	await ensureLogin()
	const result = await callSystem({
		action: 'create',
		payload: {
			name: payload.name,
			description: payload.description || '',
			chip: payload.chip || 'unknown',
			sensors: payload.sensors || [],
			controls: payload.controls || [],
			code_file_path: payload.code_file_path || ''
		}
	})
	return toSystem(result.system)
}

// 删除系统时由云函数一并清理 sensor_data / control_log
export async function deleteSystem(id) {
	await ensureLogin()
	await callSystem({ action: 'remove', systemId: id })
}

// 某个系统的传感器最新数据
export async function listSensorData(systemId) {
	await ensureLogin()
	if (!systemId) return []
	const rows = await fetchAll((skip) =>
		db().collection('sensor_data').where({ system_id: systemId }).orderBy('updated_at', 'desc').skip(skip).limit(PAGE_SIZE)
	)
	return rows.map((row) => ({
		key: row.key,
		value: row.value,
		unit: row.unit || '',
		online: row.online !== false,
		updated_at: row.updated_at || null
	}))
}

// 记录一次控制指令，并顺手发到巴法云命令主题（设备订阅后执行）
export async function sendControl(systemId, controlKey, command) {
	await ensureLogin()
	const result = await callSystem({ action: 'control', systemId, controlKey, command })
	const control = result && result.control

	if (control) {
		try {
			const res = await wx.cloud.callFunction({
				name: 'bemfa',
				data: { action: 'command', systemId, controlKey: control.key, value: control.value }
			})
			const published = res && res.result
			if (!published || !published.ok) {
				console.warn('[api] bemfa command skipped:', (published && published.error) || 'unknown')
			}
		} catch (error) {
			// 云函数没配置主题/私钥时不影响本地记录
			console.warn('[api] bemfa command failed:', (error && (error.errMsg || error.message)) || error)
		}
	}

	return control
}

// 远程让设备 AI 说话：文字经云函数 bemfa 发到 ctrl 主题
export async function sendDeviceCommand(systemId, key, value) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({
		name: 'bemfa',
		data: { action: 'deviceCommand', systemId, key, value }
	})
	const result = (res && res.result) || {}
	if (!result.ok) throw new Error(result.error || '发送失败')
	return result
}

export async function playDemo(systemId) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({
		name: 'bemfa',
		data: { action: 'demo', systemId }
	})
	const result = (res && res.result) || {}
	if (!result.ok) throw new Error(result.error || '发送失败')
	return result
}

// 最近的操作记录
export async function listControlLogs(systemId, limit = 5) {
	await ensureLogin()
	if (!systemId) return []
	const res = await db()
		.collection('control_log')
		.where({ system_id: systemId })
		.orderBy('created_at', 'desc')
		.limit(Math.max(1, Math.min(Number(limit) || 5, PAGE_SIZE)))
		.get()
	return (res && res.data) || []
}

// 告警记录（跌倒、设备被碰倒、长时间无响应等）
export async function listAlerts(systemId, limit = 5) {
	await ensureLogin()
	if (!systemId) return []
	const res = await db()
		.collection('alerts')
		.where({ system_id: systemId })
		.orderBy('created_at', 'desc')
		.limit(Math.max(1, Math.min(Number(limit) || 5, PAGE_SIZE)))
		.get()
	return (res && res.data) || []
}

// 确认一条告警（只能确认自己的）
export async function ackAlert(alertId) {
	await ensureLogin()
	if (!alertId) throw new Error('缺少告警 ID')
	await callSystem({ action: 'ackAlert', alertId })
}

// 配置巴法云数据源（topic 留空表示断开）
export async function setBemfaSource(systemId, topic, type = 1) {
	await ensureLogin()
	return callSystem({ action: 'setSource', systemId, topic, type })
}

// 配置摄像头主题
export async function setCameraSource(systemId, topic, type = 1) {
	await ensureLogin()
	return callSystem({ action: 'setCamera', systemId, topic, type })
}

// 生成/关闭分享码（owner）
export async function createShare(systemId, mode = 'control') {
	await ensureLogin()
	return callSystem({ action: 'createShare', systemId, mode })
}

export async function disableShare(systemId) {
	await ensureLogin()
	return callSystem({ action: 'disableShare', systemId })
}

// 访客：按分享码读取系统
export async function getShared(code) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({ name: 'system', data: { action: 'getShared', code } })
	const result = res && res.result
	if (!result || !result.ok) {
		const error = new Error((result && result.error) || '分享码无效')
		error.code = (result && result.code) || 'SHARE_FAILED'
		throw error
	}
	return result
}

// 访客：按分享码控制，并发布到巴法云
export async function controlShared(code, controlKey, command) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({ name: 'system', data: { action: 'controlShared', code, controlKey, command } })
	const result = res && res.result
	if (!result || !result.ok) {
		const error = new Error((result && result.error) || '控制失败')
		error.code = (result && result.code) || 'CONTROL_FAILED'
		throw error
	}
	const control = result.control
	if (control) {
		try {
			await wx.cloud.callFunction({
				name: 'bemfa',
				data: { action: 'commandShared', code, controlKey: control.key, value: control.value }
			})
		} catch (error) {
			console.warn('[api] shared command publish skipped', error && error.message)
		}
	}
	return control
}

// 同步摄像头主题的最新消息（URL 或状态文字）
export async function syncCamera(systemId) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({ name: 'bemfa', data: { action: 'camera', systemId } })
	const result = res && res.result
	if (!result || !result.ok) {
		const error = new Error((result && result.error) || '同步失败')
		error.code = (result && result.code) || 'SYNC_FAILED'
		throw error
	}
	return result
}

// 从巴法云拉取一次数据（云函数里用 BEMFA_UID 访问，不会下发到小程序）
export async function syncBemfa(systemId) {
	await ensureLogin()
	const res = await wx.cloud.callFunction({ name: 'bemfa', data: { action: 'sync', systemId } })
	const result = res && res.result
	if (!result || !result.ok) {
		const error = new Error((result && result.error) || '同步失败')
		error.code = (result && result.code) || 'SYNC_FAILED'
		throw error
	}
	return result
}
