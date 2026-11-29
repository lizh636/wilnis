/**
 * 展示层工具：纯函数，不依赖云服务，各页面共用。
 */

// 设备超过这个时间没有上报，就按离线处理
export const ONLINE_WINDOW_MS = 90 * 1000

function pad(num) {
	return num < 10 ? '0' + num : String(num)
}

// 后端时间（Date / ISO 字符串 / 秒或毫秒时间戳）统一转成毫秒，解析失败返回 0
export function toTimestamp(value) {
	if (value instanceof Date) {
		const time = value.getTime()
		return isNaN(time) ? 0 : time
	}
	if (typeof value === 'number' && isFinite(value)) return value
	const text = String(value === null || value === undefined ? '' : value).trim()
	if (!text) return 0
	// 云开发可能把时间戳存成字符串：13 位按毫秒、10 位按秒
	if (/^\d{13}$/.test(text)) return Number(text)
	if (/^\d{10}$/.test(text)) return Number(text) * 1000
	let ts = Date.parse(text)
	if (isNaN(ts)) {
		// 部分运行时只认 3 位毫秒，先裁掉多余的小数位
		ts = Date.parse(text.replace(/\.(\d{3})\d+/, '.$1'))
	}
	if (isNaN(ts)) {
		// iOS 对 "2026-10-22 10:57:00" 这类格式支持较差，换成斜杠再试一次
		ts = Date.parse(text.replace(/-/g, '/').replace('T', ' ').replace(/\.\d+/, ''))
	}
	return isNaN(ts) ? 0 : ts
}

// 错误 -> 可读文案（保留 message / errMsg / code / status，方便排查）
export function describeError(error) {
	if (!error) return '未知错误'
	const parts = []
	const message = error.message || ''
	if (message) parts.push(message)
	if (error.errMsg && error.errMsg !== message) parts.push(error.errMsg)
	if (error.code !== undefined && error.code !== null && error.code !== '') parts.push('错误码 ' + error.code)
	if (error.status) parts.push('HTTP ' + error.status)
	if (!parts.length) return String(error)
	return parts.join('\n')
}

export function formatBytes(size) {
	const value = Number(size) || 0
	if (value <= 0) return ''
	if (value < 1024) return value + ' B'
	if (value < 1024 * 1024) return (value / 1024).toFixed(1) + ' KB'
	return (value / 1024 / 1024).toFixed(2) + ' MB'
}

export function formatRelativeTime(value, nowMs) {
	const ts = toTimestamp(value)
	if (!ts) return ''
	// nowMs 由调用方传入时可以跟着轮询刷新（见详情页），不传就用当前时间
	const now = typeof nowMs === 'number' && isFinite(nowMs) && nowMs > 0 ? nowMs : Date.now()
	const diff = now - ts
	if (diff < 30 * 1000) return '刚刚'
	if (diff < 60 * 60 * 1000) return Math.max(1, Math.floor(diff / 60000)) + ' 分钟前'
	if (diff < 24 * 60 * 60 * 1000) return Math.floor(diff / 3600000) + ' 小时前'
	if (diff < 7 * 24 * 60 * 60 * 1000) return Math.floor(diff / 86400000) + ' 天前'
	const date = new Date(ts)
	return `${date.getMonth() + 1}月${date.getDate()}日 ${pad(date.getHours())}:${pad(date.getMinutes())}`
}

// 一条传感器记录是否还“新鲜”
export function isFreshEntry(entry) {
	if (!entry || entry.online === false) return false
	const ts = toTimestamp(entry.updated_at)
	return ts > 0 && Date.now() - ts <= ONLINE_WINDOW_MS
}

// 人体姿态 -> 中文（约定值，未知值原样显示）
const POSTURE_LABELS = {
	standing: '站立',
	stand: '站立',
	upright: '站立',
	sitting: '坐姿',
	sit: '坐姿',
	lying: '躺卧',
	lie: '躺卧',
	lying_down: '躺卧',
	fallen: '倒地',
	fall: '倒地',
	on_floor: '倒地',
	unknown: '未知'
}

export function formatPosture(value) {
	if (value === null || value === undefined || value === '') return '未知'
	const key = String(value).trim().toLowerCase()
	return POSTURE_LABELS[key] || String(value)
}

// 传感器读数 -> 显示文本，兼容数字字符串、布尔量
export function formatSensorValue(entry, sensor) {
	if (!entry) return '--'
	const value = entry.value
	if (value === null || value === undefined || value === '') return '--'

	if (sensor && sensor.key === 'posture') return formatPosture(value)

	if (sensor && sensor.key === 'smoke_alarm') {
		const on = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
		return on ? '超标' : '正常'
	}

	if (sensor && sensor.key === 'presence') {
		const on = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
		return on ? '有人' : '无人'
	}

	if (sensor && sensor.key === 'distance') {
		const n = Number(value)
		return Number.isFinite(n) ? Math.round(n) + ' cm' : '--'
	}

	if (sensor && sensor.key === 'air_level') {
		const n = Number(value)
		return Number.isFinite(n) ? String(Math.round(n)) : '--'
	}

	if (sensor && sensor.key === 'water_level') {
		const n = Number(value)
		return Number.isFinite(n) ? Math.round(n) + '%' : '--'
	}

	if (sensor && sensor.key === 'flame') {
		const on = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
		return on ? '有火焰' : '正常'
	}

	if (sensor && sensor.key === 'air_quality') {
		const bad = value === true || value === 1 || value === '1' || value === 'true' || value === 'on'
		return bad ? '超标' : '正常'
	}

	if (sensor && sensor.type === 'boolean') {
		if (value === true || value === 1 || value === '1' || value === 'true' || value === 'on') return '开'
		if (value === false || value === 0 || value === '0' || value === 'false' || value === 'off') return '关'
	}

	const text = String(value).trim()
	const numeric = typeof value === 'number' || /^-?\d+(\.\d+)?$/.test(text)
	if (numeric) {
		const num = Number(value)
		if (isFinite(num)) return String(Math.round(num * 100) / 100)
	}
	return text
}

// 状态栏高度（旧接口兜底）
export function getStatusBarHeight() {
	try {
		const info = typeof uni.getWindowInfo === 'function' ? uni.getWindowInfo() : uni.getSystemInfoSync()
		return (info && info.statusBarHeight) || 20
	} catch (e) {
		return 20
	}
}

// 自定义导航栏右侧需要给微信胶囊留出的宽度（px），避免按钮被盖住
export function getCapsuleInset() {
	try {
		// #ifdef MP-WEIXIN
		const rect = wx.getMenuButtonBoundingClientRect()
		const info = typeof uni.getWindowInfo === 'function' ? uni.getWindowInfo() : uni.getSystemInfoSync()
		const width = (info && (info.windowWidth || info.screenWidth)) || 375
		if (rect && rect.left > 0) return Math.max(12, width - rect.left + 8)
		// #endif
	} catch (e) {
		// 非微信环境忽略
	}
	return 12
}
