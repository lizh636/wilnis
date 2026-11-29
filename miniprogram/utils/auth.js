import { ensureCloud, isWechatMiniProgram, platformError } from './cloud.js'

// 云开发的身份是隐式的（云函数里用 OPENID 识别用户），所以这里只做三件事：
// 1) 拦住 H5 预览；2) 初始化云开发；3) 用 whoami 云函数验证环境是否真的可用。
// 成功一次后缓存结果，后续所有数据请求直接复用。

let sessionTask = null

function toCloudError(error) {
	const detail = String((error && (error.errMsg || error.message)) || '')
	if (/FunctionName|FUNCTION_NOT_FOUND|函数不存在/i.test(detail)) {
		return platformError(
			'云函数 system 还没部署。请按 cloudbase/README.md 把云函数上传到你的云开发环境。',
			'FUNCTION_MISSING'
		)
	}
	if (/env.*not.*exist|env.*invalid|环境不存在/i.test(detail)) {
		return platformError(
			'云开发环境 ID 不正确。请检查 utils/cloud.js 里的 CLOUD_ENV，或在云开发控制台确认环境。',
			'ENV_INVALID'
		)
	}
	return error
}

async function bootstrap() {
	if (!isWechatMiniProgram()) {
		throw platformError(
			'当前是浏览器（H5）预览环境，云开发和微信身份都不可用。请在微信开发者工具中运行小程序。',
			'UNSUPPORTED_PLATFORM'
		)
	}

	ensureCloud()

	let result
	try {
		const response = await wx.cloud.callFunction({ name: 'system', data: { action: 'whoami' } })
		result = response && response.result
	} catch (error) {
		console.error('[Auth] whoami failed', JSON.stringify({ message: error && (error.errMsg || error.message) }))
		throw toCloudError(error)
	}

	if (!result || !result.ok) {
		throw platformError((result && result.error) || '云函数 system 返回异常', (result && result.code) || 'BOOTSTRAP_FAILED')
	}
	return { openid: result.openid }
}

// 确保云开发可用；并发调用共用一个初始化任务，成功后长期缓存。
export function ensureLogin() {
	if (!sessionTask) {
		sessionTask = bootstrap().catch((error) => {
			sessionTask = null
			throw error
		})
	}
	return sessionTask
}

// 退出登录在云开发里没有意义（身份由微信会话决定），
// 保留这个函数只是为了让页面在「重新登录」时有统一入口。
export function resetLogin() {
	sessionTask = null
}
