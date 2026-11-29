import { ensureLogin } from './auth.js'

/**
 * AI 代码分析（客户端）
 *
 * 真正调模型的是云函数 analyzeCode：Key 只存在云函数环境变量里，不会下发到小程序包。
 * 这里只负责三件事：裁剪过长的代码、发起调用、把模型输出整理成稳定的数据结构。
 *
 * 为什么不是流式：微信云开发不建议客户端直接调用长耗时云函数，
 * 云函数内部用「一次性返回」更稳；页面用已等待秒数给用户反馈（见 pages/add）。
 */

// 送给模型的代码上限，超出部分截取头尾，避免超出上下文
const MAX_CODE_CHARS = 12000

const SENSOR_TYPES = ['number', 'boolean', 'string']
const CONTROL_TYPES = ['switch', 'slider', 'button']

function compactCode(code) {
	const text = String(code || '')
	if (text.length <= MAX_CODE_CHARS) return text
	const headSize = Math.floor(MAX_CODE_CHARS * 0.7)
	const tailSize = MAX_CODE_CHARS - headSize
	return text.slice(0, headSize) +
		'\n\n/* ……中间省略 ' + (text.length - MAX_CODE_CHARS) + ' 个字符…… */\n\n' +
		text.slice(-tailSize)
}

// 兼容模型输出里多余的 markdown 代码块或前后缀说明
function extractJson(text) {
	const raw = String(text || '').trim()
	if (!raw) return null

	const candidates = [raw]
	const fenced = raw.replace(/^```[a-zA-Z]*\s*/, '').replace(/\s*```$/, '')
	if (fenced !== raw) candidates.push(fenced)
	const start = raw.indexOf('{')
	const end = raw.lastIndexOf('}')
	if (start >= 0 && end > start) candidates.push(raw.slice(start, end + 1))

	for (let i = 0; i < candidates.length; i += 1) {
		try {
			return JSON.parse(candidates[i])
		} catch (e) {
			// 换下一种候选继续尝试
		}
	}
	return null
}

function normalizeKey(value, prefix, index, used) {
	let key = String(value || '')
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
	return unique
}

function normalizeSensors(list) {
	const used = Object.create(null)
	return (Array.isArray(list) ? list : [])
		.filter((item) => item && (item.key || item.label))
		.map((item, index) => {
			const key = normalizeKey(item.key || item.label, 'sensor', index, used)
			return {
				key,
				label: String(item.label || item.key || key).slice(0, 40),
				unit: String(item.unit || '').slice(0, 16),
				type: SENSOR_TYPES.indexOf(item.type) >= 0 ? item.type : 'number'
			}
		})
}

function normalizeControls(list) {
	const used = Object.create(null)
	return (Array.isArray(list) ? list : [])
		.filter((item) => item && (item.key || item.label))
		.map((item, index) => {
			const type = CONTROL_TYPES.indexOf(item.type) >= 0 ? item.type : 'switch'
			const control = {
				key: normalizeKey(item.key || item.label, 'ctrl', index, used),
				label: String(item.label || item.key || '').slice(0, 40),
				type
			}
			if (type === 'slider') {
				const max = Number(item.max)
				control.max = isFinite(max) && max > 0 ? Math.min(Math.round(max), 1000) : 100
			}
			return control
		})
}

function normalizeResult(parsed, fileName) {
	const fallbackName = String(fileName || '').replace(/\.[^.]+$/, '')
	return {
		name: String(parsed.name || '').trim() || fallbackName || '未命名系统',
		description: String(parsed.description || '').trim(),
		chip: String(parsed.chip || '').trim() || 'unknown',
		sensors: normalizeSensors(parsed.sensors),
		controls: normalizeControls(parsed.controls)
	}
}

/**
 * 用云函数 analyzeCode 分析单片机代码，提取传感器与可控项。
 * @param {string} codeText 代码内容
 * @param {string} fileName 文件名
 * @returns {Promise<{name:string,description:string,chip:string,sensors:Array,controls:Array}>}
 */
export async function analyzeSystemCode(codeText, fileName) {
	const code = String(codeText || '').trim()
	if (!code) throw new Error('代码内容为空，请重新选择或粘贴')

	await ensureLogin()

	let response
	try {
		response = await wx.cloud.callFunction({
			name: 'analyzeCode',
			data: { code: compactCode(code), fileName: String(fileName || '') }
		})
	} catch (error) {
		const detail = String((error && (error.errMsg || error.message)) || '')
		if (/FunctionName|FUNCTION_NOT_FOUND|函数不存在/i.test(detail)) {
			throw new Error('云函数 analyzeCode 还没部署，请先按 cloudbase/README.md 上传云函数')
		}
		if (/timeout|timed out|超时/i.test(detail)) {
			throw new Error('分析超时。可以换一段更短的代码，或改用响应更快的模型（云函数环境变量 LLM_MODEL）')
		}
		throw error
	}

	const result = response && response.result
	if (!result) throw new Error('云函数没有返回结果')
	if (!result.ok) throw new Error(result.error || '分析失败')

	const parsed = extractJson(result.answer)
	if (!parsed) throw new Error('分析结果解析失败，请重试或换一段代码')

	return normalizeResult(parsed, fileName)
}

// 供调试使用（页面不直接依赖）
export { compactCode, extractJson, normalizeSensors, normalizeControls }

/**
 * 通用 AI 对话：把 messages 交给 analyzeCode 云函数，返回文本。
 * 用于「AI 指令」：小程序把传感器上下文和用户指令一起发给模型。
 */
export async function aiChat(messages) {
	const list = Array.isArray(messages) ? messages : []
	if (!list.length) throw new Error('消息为空')
	await ensureLogin()
	let response
	try {
		response = await wx.cloud.callFunction({
			name: 'analyzeCode',
			data: { messages: list }
		})
	} catch (error) {
		const detail = String((error && (error.errMsg || error.message)) || '')
		if (/FunctionName|FUNCTION_NOT_FOUND|函数不存在/i.test(detail)) {
			throw new Error('云函数 analyzeCode 还没部署')
		}
		if (/timeout|timed out|超时/i.test(detail)) {
			throw new Error('AI 响应超时，请稍后再试')
		}
		throw new Error(detail || '调用 AI 失败')
	}
	const result = (response && response.result) || {}
	if (!result.ok) throw new Error(result.error || 'AI 调用失败')
	return String(result.answer || '')
}
