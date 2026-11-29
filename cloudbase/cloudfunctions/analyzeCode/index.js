/**
 * 云函数 analyzeCode —— 把单片机代码交给大模型，返回传感器/控制项 JSON
 *
 * 模型 Key 只存在云函数环境变量里，不会下发到小程序包。
 * 支持任何 OpenAI 兼容的 /chat/completions 接口：
 *   LLM_BASE_URL  例如 https://api.deepseek.com/v1
 *   LLM_API_KEY   你的 Key
 *   LLM_MODEL     例如 deepseek-chat
 *   LLM_MAX_TOKENS / LLM_TIMEOUT_MS  可选
 *
 * 注意：微信云开发不建议客户端直接调用长耗时云函数，
 * 所以这里一次性返回、并且默认用响应快的模型；云函数超时时间请调到 60 秒。
 */
const cloud = require('wx-server-sdk')
const https = require('https')
const http = require('http')
// 用 require('url').URL，避免个别旧运行时没有全局 URL
const NodeURL = require('url').URL

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const MAX_CODE_CHARS = 12000
const LLM_BASE_URL = String(process.env.LLM_BASE_URL || 'https://api.deepseek.com/v1').replace(/\/+$/, '')
const LLM_API_KEY = String(process.env.LLM_API_KEY || '')   /* 只能在云函数环境变量里配置，不要把 Key 写进仓库 */
const LLM_MODEL = String(process.env.LLM_MODEL || 'deepseek-chat')
const MAX_TOKENS = Number(process.env.LLM_MAX_TOKENS || 1500)
const TIMEOUT_MS = Number(process.env.LLM_TIMEOUT_MS || 45000)

const SYSTEM_PROMPT = [
	'你是嵌入式系统分析专家。请阅读用户提供的单片机代码，识别其中被采集的数据（传感器读数）和可远程控制的对象（执行器）。',
	'要求：',
	'1. 只输出一个 JSON 对象，不要输出解释文字，不要使用 markdown 代码块。',
	'2. 结构如下：',
	'{"name":"系统名称","description":"一句话描述","chip":"主控芯片型号","sensors":[{"key":"唯一标识","label":"显示名","unit":"单位，没有就留空","type":"number|boolean|string"}],"controls":[{"key":"唯一标识","label":"显示名","type":"switch|slider|button","max":100}]}',
	'3. key 用小写英文、数字或下划线，同一系统内不能重复；设备上报数据时会用到。',
	'4. sensors 只放代码里真实读取的数据；controls 只放代码里真实可控制的执行器（LED、继电器、电机、风扇、蜂鸣器等）。',
	'5. 滑条类控制（风扇转速、亮度等）给 max 一个合理上限，默认 100；其它类型可以省略 max。',
	'6. 如果代码里没有明确的芯片型号，chip 填 "unknown"。',
	'7. 最多输出 20 个 sensors 和 20 个 controls，优先保留最重要的。'
].join('\n')

function buildUserPrompt(code, fileName) {
	const name = String(fileName || '未命名文件')
	return `文件名：${name}\n\n代码内容：\n${code}`
}

function requestJson(urlString, options) {
	return new Promise((resolve, reject) => {
		let url
		try {
			url = new NodeURL(urlString)
		} catch (error) {
			reject(new Error('LLM_BASE_URL 不是合法地址'))
			return
		}
		const lib = url.protocol === 'http:' ? http : https
		const payload = options.body
		const req = lib.request({
			protocol: url.protocol,
			hostname: url.hostname,
			port: url.port || (url.protocol === 'http:' ? 80 : 443),
			path: url.pathname + url.search,
			method: options.method || 'POST',
			headers: Object.assign({
				'Content-Type': 'application/json',
				'Content-Length': Buffer.byteLength(payload)
			}, options.headers || {}),
			timeout: TIMEOUT_MS
		}, (res) => {
			let raw = ''
			res.setEncoding('utf8')
			res.on('data', (chunk) => { raw += chunk })
			res.on('end', () => resolve({ status: res.statusCode, body: raw }))
		})
		req.on('timeout', () => {
			req.destroy(new Error('模型接口超时（' + TIMEOUT_MS + 'ms）'))
		})
		req.on('error', (error) => reject(error))
		req.write(payload)
		req.end()
	})
}

function extractErrorMessage(raw) {
	try {
		const parsed = JSON.parse(raw)
		if (parsed && parsed.error) {
			return typeof parsed.error === 'string' ? parsed.error : (parsed.error.message || JSON.stringify(parsed.error))
		}
		if (parsed && parsed.message) return parsed.message
	} catch (error) {
		// 不是 JSON，直接把前 200 个字符带回去
	}
	return String(raw || '').slice(0, 200)
}

exports.main = async (event) => {
	const { OPENID } = cloud.getWXContext()
	if (!OPENID) {
		return { ok: false, error: '请在小程序内调用' }
	}
	if (!LLM_API_KEY) {
		return { ok: false, error: '云函数没有配置 LLM_API_KEY，请在云开发控制台的函数配置里添加环境变量' }
	}

	// 通用对话模式：小程序 AI 指令传 messages 进来，原样交给模型
	const customMessages = Array.isArray(event && event.messages) ? event.messages : null
	if (customMessages) {
		const messages = customMessages
			.slice(-12)
			.map((item) => {
				if (!item || typeof item !== 'object') return null
				const role = item.role === 'system' || item.role === 'assistant' ? item.role : 'user'
				const content = String(item.content || '').slice(0, 4000)
				return content ? { role, content } : null
			})
			.filter(Boolean)
		if (!messages.length) return { ok: false, error: '消息内容为空' }

		const body = JSON.stringify({
			model: LLM_MODEL,
			temperature: 0.2,
			max_tokens: MAX_TOKENS,
			stream: false,
			messages
		})

		let response
		try {
			response = await requestJson(LLM_BASE_URL + '/chat/completions', {
				method: 'POST',
				headers: { Authorization: 'Bearer ' + LLM_API_KEY },
				body
			})
		} catch (error) {
			console.error('[analyzeCode] chat request failed', error)
			return { ok: false, error: (error && error.message) || '调用模型失败' }
		}
		if (response.status < 200 || response.status >= 300) {
			return { ok: false, error: '模型接口返回 ' + response.status + '：' + extractErrorMessage(response.body) }
		}
		let parsed = null
		try {
			parsed = JSON.parse(response.body)
		} catch (error) {
			return { ok: false, error: '模型返回的不是 JSON' }
		}
		const choice = parsed && parsed.choices && parsed.choices[0]
		const answer = choice && choice.message && choice.message.content
		if (!answer) return { ok: false, error: '模型没有返回内容' }
		return { ok: true, answer: String(answer), model: LLM_MODEL }
	}

	const code = String((event && event.code) || '').trim().slice(0, MAX_CODE_CHARS)
	if (!code) {
		return { ok: false, error: '代码内容为空' }
	}
	const fileName = String((event && event.fileName) || '').slice(0, 120)

	const body = JSON.stringify({
		model: LLM_MODEL,
		temperature: 0.2,
		max_tokens: MAX_TOKENS,
		stream: false,
		messages: [
			{ role: 'system', content: SYSTEM_PROMPT },
			{ role: 'user', content: buildUserPrompt(code, fileName) }
		]
	})

	let response
	try {
		response = await requestJson(LLM_BASE_URL + '/chat/completions', {
			method: 'POST',
			headers: { Authorization: 'Bearer ' + LLM_API_KEY },
			body
		})
	} catch (error) {
		console.error('[analyzeCode] request failed', error)
		return { ok: false, error: (error && error.message) || '调用模型失败' }
	}

	if (response.status < 200 || response.status >= 300) {
		console.error('[analyzeCode] model error', response.status, String(response.body).slice(0, 500))
		return { ok: false, error: '模型接口返回 ' + response.status + '：' + extractErrorMessage(response.body) }
	}

	let parsed
	try {
		parsed = JSON.parse(response.body)
	} catch (error) {
		return { ok: false, error: '模型返回的不是 JSON' }
	}

	const choice = parsed && parsed.choices && parsed.choices[0]
	const answer = choice && choice.message && choice.message.content
	if (!answer) {
		return { ok: false, error: '模型没有返回内容' }
	}

	return { ok: true, answer: String(answer), model: LLM_MODEL }
}
