/**
 * 微信云开发客户端接入层
 *
 * 这里不再依赖 WorkBuddy Cloud SDK：
 *   - 数据读写走云开发数据库（见 utils/api.js）
 *   - 需要服务端校验的写操作走云函数 system / device（见 cloudbase/）
 *   - AI 代码分析走云函数 analyzeCode（模型 Key 只存在云函数环境变量里）
 *
 * 只有两个值需要按你的云环境改：CLOUD_ENV、DEVICE_ENDPOINT。
 */

// 云开发环境 ID。留空时使用小程序的「默认环境」（只有一个环境时可以留空）。
export const CLOUD_ENV = ''   // TODO: 填你自己的云开发环境 ID（只有一个环境时可留空）

// 设备上报地址：填云开发控制台「HTTP 访问服务」里给 device 函数配的完整地址，
// 例如 https://prod-1a2b3c.service.tcloudbase.com/device
export const DEVICE_ENDPOINT = ''

let inited = false

// 只有微信小程序运行时才有 getAccountInfoSync；
// H5 里 wx 只是 uni 的别名（window.wx = uni），不能用来判断环境。
export function isWechatMiniProgram() {
	return typeof wx !== 'undefined' && !!wx && typeof wx.getAccountInfoSync === 'function'
}

export function platformError(message, code) {
	const error = new Error(message)
	error.code = code
	return error
}

function cloudApi() {
	if (typeof wx === 'undefined' || !wx || !wx.cloud) return null
	return wx.cloud
}

/**
 * 初始化云开发。重复调用无副作用。
 * 未开通云开发 / 跑在浏览器里时会抛出带 code 的错误，方便页面给出准确提示。
 */
export function ensureCloud() {
	if (inited) return

	const api = cloudApi()
	if (!api) {
		throw platformError(
			'当前环境没有 wx.cloud。请在微信开发者工具中打开小程序，并确认已在微信公众平台开通「云开发」。',
			'CLOUD_MISSING'
		)
	}

	// traceUser 会把用户访问记录到云开发控制台的「用户管理」，方便排查
	if (CLOUD_ENV) api.init({ env: CLOUD_ENV, traceUser: true })
	else api.init({ traceUser: true })

	inited = true
}

export function getCloud() {
	ensureCloud()
	return wx.cloud
}

/**
 * 设备上报地址。DEVICE_ENDPOINT 优先；没填时按旧版 HTTP 访问服务的域名规则拼一个，
 * 新版网关（*.api.tcloudbasegateway.com/v1/functions/xxx）请直接填 DEVICE_ENDPOINT。
 */
export function getDeviceEndpoint() {
	const explicit = String(DEVICE_ENDPOINT || '').trim()
	if (explicit) return explicit.replace(/\/+$/, '')
	const env = String(CLOUD_ENV || '').trim()
	if (env) return 'https://' + env + '.service.tcloudbase.com/device'
	return ''
}
