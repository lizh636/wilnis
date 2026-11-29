/**
 * 云函数集成测试（不需要云环境）
 *
 * 用内存版 wx-server-sdk 跑真实的云函数代码，覆盖：
 *   - system：whoami / 创建校验 / 级联删除 / 权限隔离 / 控制指令归一化
 *   - device：鉴权、上报 upsert、未知传感器过滤、指令下发与去重
 *   - analyzeCode：请求构造、模型错误转换、缺 Key 提示（用本地假模型服务）
 *
 * 运行：node cloudbase/tests/cloud-functions.test.js
 */
const Module = require('module')
const http = require('http')
const path = require('path')
const fake = require('./fake-cloud.js')

const originalLoad = Module._load
Module._load = function (request) {
	if (request === 'wx-server-sdk') return fake.cloud
	return originalLoad.apply(this, arguments)
}

const FUNCTIONS = path.resolve(__dirname, '..', 'cloudfunctions')

let passed = 0
let failed = 0

function check(name, cond, extra) {
	if (cond) {
		passed += 1
		console.log('PASS ' + name)
	} else {
		failed += 1
		console.log('FAIL ' + name + (extra ? '  ' + JSON.stringify(extra) : ''))
	}
}

function eq(name, got, want) {
	check(name, JSON.stringify(got) === JSON.stringify(want), { got, want })
}

async function run() {
	fake.reset()
	fake.state.openid = 'openid-alice'

	const system = require(path.join(FUNCTIONS, 'system/index.js'))
	const device = require(path.join(FUNCTIONS, 'device/index.js'))

	// ---------------- system ----------------
	const who = await system.main({ action: 'whoami' })
	eq('whoami 返回 openid', who, { ok: true, openid: 'openid-alice' })

	const badName = await system.main({ action: 'create', payload: { name: '   ' } })
	eq('创建时校验名称', badName.code, 'INVALID_NAME')

	const empty = await system.main({ action: 'create', payload: { name: '空', sensors: [], controls: [] } })
	eq('创建时校验内容', empty.code, 'EMPTY_PAYLOAD')

	const created = await system.main({
		action: 'create',
		payload: {
			name: '温室',
			description: '测试',
			chip: 'ESP32',
			code_file_path: 'a.ino',
			sensors: [
				{ key: 'Temperature', label: '温度', unit: 'C', type: 'number' },
				{ key: 'light', label: '光照', unit: 'lux', type: 'bogus' },
				{ key: 'light', label: '光照2' },
				{ key: '', label: '' }
			],
			controls: [
				{ key: 'fan', label: '风扇', type: 'slider', max: 9999 },
				{ key: 'fan', label: '风扇2', type: 'slider', max: 0 },
				{ key: 'led', label: '灯', type: 'switch' },
				{ key: 'beep', label: '蜂鸣器', type: 'button' }
			]
		}
	})
	check('创建系统成功', created.ok === true, created)
	const sys = created.system
	check('access_key 格式正确', /^wk_[0-9a-f]{24}$/.test(sys.access_key), sys.access_key)
	check('写入 _openid', sys._openid === 'openid-alice', sys._openid)
	eq('sensor key 归一化', sys.sensors[0].key, 'temperature')
	eq('非法 type 兜底', sys.sensors[1].type, 'number')
	eq('重复 key 去重', sys.sensors[2].key, 'light_2')
	eq('空 label 被过滤', sys.sensors.length, 3)
	eq('slider max 上限截断', sys.controls[0].max, 1000)
	eq('slider max 非法兜底', sys.controls[1].max, 100)
	eq('control key 去重', sys.controls[1].key, 'fan_2')
	check('created_at 是 Date', sys.created_at instanceof Date, typeof sys.created_at)
	eq('last_report_at 初始为 null', sys.last_report_at, null)

	// ---------------- device ----------------
	const badKey = await device.main({ httpMethod: 'POST', body: JSON.stringify({ key: 'wk_nope', readings: [] }) })
	eq('错误 access_key -> 401', badKey.statusCode, 401)

	const options = await device.main({ httpMethod: 'OPTIONS' })
	eq('OPTIONS -> 204', options.statusCode, 204)

	const badAction = await device.main({
		httpMethod: 'POST',
		queryStringParameters: { action: 'whatever' },
		body: JSON.stringify({ key: sys.access_key })
	})
	eq('未知 action -> 400', badAction.statusCode, 400)

	const wrongMethod = await device.main({
		httpMethod: 'GET',
		queryStringParameters: { action: 'report', key: sys.access_key }
	})
	eq('GET 上报 -> 405', wrongMethod.statusCode, 405)

	const report = await device.main({
		httpMethod: 'POST',
		queryStringParameters: { action: 'report' },
		body: JSON.stringify({
			key: sys.access_key,
			readings: [
				{ key: 'temperature', value: 25.6 },
				{ key: 'light', value: 320 },
				{ key: 'foo', value: 1 },
				{ key: 'temperature', value: 99 },
				{ key: 'light', value: { nested: true } }
			]
		})
	})
	const reportBody = JSON.parse(report.body)
	eq('上报接受条数', reportBody.accepted, 2)
	check('未知/非法读数进 unknown', reportBody.unknown.indexOf('foo') >= 0, reportBody.unknown)

	const sensorRows = (await fake.cloud.database().collection('sensor_data').get()).data
	eq('重复 key 只落一条', sensorRows.filter((r) => r.key === 'temperature').length, 1)

	const temp = (await fake.cloud.database().collection('sensor_data').doc(sys._id + '__temperature').get()).data
	eq('sensor_data _id 规则', temp._id, sys._id + '__temperature')
	eq('读数落库', temp.value, 25.6)
	eq('单位取自传感器定义', temp.unit, 'C')
	eq('_openid 继承系统所有者', temp._openid, 'openid-alice')

	const sysAfter = (await fake.cloud.database().collection('systems').doc(sys._id).get()).data
	check('last_report_at 已更新', sysAfter.last_report_at instanceof Date, typeof sysAfter.last_report_at)

	// ---------------- 控制指令 ----------------
	const notFound = await system.main({ action: 'control', systemId: sys._id, controlKey: 'nope', command: { value: 1 } })
	eq('未知控制项被拒', notFound.code, 'UNKNOWN_CONTROL')

	const sw = await system.main({ action: 'control', systemId: sys._id, controlKey: 'led', command: { value: 1 } })
	eq('开关值归一化为布尔', sw.control.value, true)
	const sl = await system.main({ action: 'control', systemId: sys._id, controlKey: 'fan', command: { value: 99999 } })
	eq('滑条值按 max 截断', sl.control.value, 1000)
	const bt = await system.main({ action: 'control', systemId: sys._id, controlKey: 'beep', command: { value: 'x' } })
	eq('按钮固定为 trigger', bt.control.value, 'trigger')

	const poll1 = await device.main({
		httpMethod: 'GET',
		queryStringParameters: { action: 'commands', key: sys.access_key }
	})
	const cmds = JSON.parse(poll1.body).commands
	eq('拉取到 3 条指令', cmds.length, 3)
	eq('指令按时间升序', cmds.map((c) => c.control_key), ['led', 'fan', 'beep'])
	eq('指令带 type 字段', cmds[0].type, 'switch')

	const poll2 = await device.main({
		httpMethod: 'GET',
		queryStringParameters: { action: 'commands', key: sys.access_key }
	})
	eq('已下发的不重复返回', JSON.parse(poll2.body).commands.length, 0)

	// ---------------- 告警 ----------------
	const tilt = await device.main({
		httpMethod: 'POST',
		queryStringParameters: { action: 'alert' },
		body: JSON.stringify({ key: sys.access_key, type: 'tilt', message: '设备被碰倒', posture: 'standing' })
	})
	const tiltBody = JSON.parse(tilt.body)
	eq('碰倒告警返回 200', tilt.statusCode, 200)
	check('碰倒告警带 id', !!tiltBody.id, tiltBody)

	await device.main({
		httpMethod: 'POST',
		queryStringParameters: { action: 'alert' },
		body: JSON.stringify({ key: sys.access_key, type: 'fall', posture: 'fallen' })
	})
	const sysAlert = (await fake.cloud.database().collection('systems').doc(sys._id).get()).data
	eq('摔倒告警默认 critical', sysAlert.last_alert_level, 'critical')
	eq('系统标记未确认', sysAlert.last_alert_acked, false)

	const alertRows = (await fake.cloud.database().collection('alerts').get()).data
	eq('告警条数', alertRows.length, 2)
	eq('摔倒告警默认文案', alertRows[1].message, '检测到人员跌倒')
	eq('告警继承系统所有者', alertRows[0]._openid, 'openid-alice')

	const getAlert = await device.main({
		httpMethod: 'GET',
		queryStringParameters: { action: 'alert', key: sys.access_key }
	})
	eq('GET 告警 -> 405', getAlert.statusCode, 405)

	const ack1 = await system.main({ action: 'ackAlert', alertId: tiltBody.id })
	eq('确认告警成功', ack1.ok, true)
	const ackedRow = (await fake.cloud.database().collection('alerts').doc(tiltBody.id).get()).data
	eq('告警标记已确认', ackedRow.acked, true)

	const sysAfterAck1 = (await fake.cloud.database().collection('systems').doc(sys._id).get()).data
	eq('仍有未确认告警时系统保持未确认', sysAfterAck1.last_alert_acked, false)

	const fallRow = alertRows.find((row) => row.type === 'fall')
	const ack2 = await system.main({ action: 'ackAlert', alertId: fallRow._id })
	eq('确认第二条成功', ack2.ok, true)
	const sysAfterAck2 = (await fake.cloud.database().collection('systems').doc(sys._id).get()).data
	eq('全部确认后系统标记已确认', sysAfterAck2.last_alert_acked, true)

	fake.state.openid = 'openid-bob'
	const ackForbidden = await system.main({ action: 'ackAlert', alertId: fallRow._id })
	eq('不能确认他人告警', ackForbidden.code, 'FORBIDDEN')
	fake.state.openid = 'openid-alice'

	const ackMissing = await system.main({ action: 'ackAlert', alertId: 'nope' })
	eq('确认不存在的告警', ackMissing.code, 'NOT_FOUND')

	// ---------------- 权限隔离 ----------------
	fake.state.openid = 'openid-bob'
	const forbidden = await system.main({ action: 'control', systemId: sys._id, controlKey: 'led', command: { value: true } })
	eq('不能控制他人系统', forbidden.code, 'FORBIDDEN')
	const forbiddenRemove = await system.main({ action: 'remove', systemId: sys._id })
	eq('不能删除他人系统', forbiddenRemove.code, 'FORBIDDEN')

	fake.state.openid = 'openid-alice'
	const removed = await system.main({ action: 'remove', systemId: sys._id })
	eq('删除系统成功', removed.ok, true)
	check('级联删除传感器数据', removed.removed.sensors >= 2, removed.removed)
	check('级联删除指令日志', removed.removed.logs === 3, removed.removed)
	check('级联删除告警', removed.removed.alerts === 2, removed.removed)

	// ---------------- analyzeCode ----------------
	let captured = null
	const server = http.createServer((req, res) => {
		let body = ''
		req.on('data', (chunk) => { body += chunk })
		req.on('end', () => {
			captured = { url: req.url, auth: req.headers.authorization, body: JSON.parse(body) }
			if (captured.body.model === 'broken') {
				res.writeHead(401, { 'Content-Type': 'application/json' })
				res.end(JSON.stringify({ error: { message: 'invalid api key' } }))
				return
			}
			res.writeHead(200, { 'Content-Type': 'application/json' })
			res.end(JSON.stringify({
				choices: [{ message: { content: '{"name":"温室","sensors":[{"key":"temp","label":"温度"}],"controls":[]}' } }]
			}))
		})
	})
	await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve))
	const port = server.address().port

	process.env.LLM_BASE_URL = 'http://127.0.0.1:' + port + '/v1'
	process.env.LLM_API_KEY = 'test-key'
	process.env.LLM_MODEL = 'fast-model'

	const analyzePath = require.resolve(path.join(FUNCTIONS, 'analyzeCode/index.js'))
	delete require.cache[analyzePath]
	const analyze = require(analyzePath)

	const ai = await analyze.main({ code: 'void setup(){}', fileName: 'demo.ino' })
	check('分析成功并回传模型原文', ai.ok === true && typeof ai.answer === 'string', ai)
	eq('请求路径正确', captured.url, '/v1/chat/completions')
	eq('Authorization 头正确', captured.auth, 'Bearer test-key')
	eq('请求使用配置的模型', captured.body.model, 'fast-model')
	check('prompt 包含代码', captured.body.messages[1].content.indexOf('void setup') >= 0)
	eq('显式关闭流式', captured.body.stream, false)

	process.env.LLM_MODEL = 'broken'
	delete require.cache[analyzePath]
	const analyzeBroken = require(analyzePath)
	const aiBad = await analyzeBroken.main({ code: 'x' })
	check('模型 401 转成可读错误', aiBad.ok === false && /401/.test(aiBad.error) && /invalid api key/.test(aiBad.error), aiBad)

	delete process.env.LLM_API_KEY
	delete require.cache[analyzePath]
	const analyzeNoKey = require(analyzePath)
	const aiNoKey = await analyzeNoKey.main({ code: 'x' })
	check('缺 Key 时给出明确提示', aiNoKey.ok === false && /LLM_API_KEY/.test(aiNoKey.error), aiNoKey)

	server.close()

	// ---------------- 巴法云同步 ----------------
	fake.reset()
	fake.state.openid = 'openid-alice'

	let eventLatest = null
	let airLatest = null
	let envLatest = { msg: '', unix: 0, online: false }
	let latest = {
		msg: JSON.stringify({
			readings: [{ key: 'temperature', value: 28 }, { key: 'smoke', value: 130 }],
			alert: { type: 'smoke', level: 'critical', message: '烟雾浓度超限' }
		}),
		unix: 1700000120,
		online: true
	}
	let publishCalls = []
	let createCalls = 0
	let failFirstPublish = true
	let imageLatest = null
	const bemfaServer = http.createServer((req, res) => {
		const url = new URL(req.url, 'http://localhost')
		let raw = ''
		req.on('data', (chunk) => { raw += chunk })
		req.on('end', () => {
			const send = (payload) => {
				res.writeHead(200, { 'Content-Type': 'application/json' })
				res.end(JSON.stringify(payload))
			}
			if (url.pathname === '/vb/api/v2/topicInfo') {
				const topic = url.searchParams.get('topic') || ''
				const picked = topic.endsWith('env') ? envLatest : latest
				const requested = url.searchParams.get('topic') || ''
				let data = picked
				if (requested.endsWith('event')) data = eventLatest
				else if (requested.endsWith('data')) data = airLatest
				send({ code: 0, msg: 'success', data })
				return
			}
			if (url.pathname === '/vb/api/v1/imagesTopicList') {
				send({ code: 0, msg: 'success', data: { array: imageLatest ? [imageLatest] : [] } })
				return
			}
			if (url.pathname === '/va/postJsonMsg') {
				const body = raw ? JSON.parse(raw) : {}
				publishCalls.push(body)
				if (failFirstPublish) {
					failFirstPublish = false
					send({ code: 40004, message: 'Uid or topic err' })
					return
				}
				send({ code: 0, message: 'OK' })
				return
			}
			if (url.pathname === '/v1/createTopic') {
				createCalls += 1
				send({ code: 0, message: 'OK' })
				return
			}
			res.writeHead(404, { 'Content-Type': 'application/json' })
			res.end('{}')
		})
	})
	await new Promise((resolve) => bemfaServer.listen(0, '127.0.0.1', resolve))
	const bemfaPort = bemfaServer.address().port

	process.env.BEMFA_UID = 'test-uid'
	process.env.BEMFA_BASE = 'http://127.0.0.1:' + bemfaPort
	process.env.BEMFA_PRO_BASE = 'http://127.0.0.1:' + bemfaPort
	const bemfaPath = require.resolve(path.join(FUNCTIONS, 'bemfa/index.js'))
	delete require.cache[bemfaPath]
	const bemfa = require(bemfaPath)

	const made = await system.main({
		action: 'create',
		payload: {
			name: '实验室',
			sensors: [
				{ key: 'temperature', label: '温度', unit: 'C' },
				{ key: 'smoke', label: '烟雾', unit: 'ppm' }
			],
			controls: [
				{ key: 'fan', label: '排风', type: 'switch' },
				{ key: 'alarm', label: '声光报警', type: 'button' }
			],
			bemfa_topic: 'lab001'
		}
	})
	const lab = made.system

	const first = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('巴法云同步成功', first.ok, true)
	eq('应用 1 条最新消息', first.applied, 1)
	eq('产生 1 条告警', first.alerts, 1)
	eq('游标推进到最新', first.lastUnix, 1700000120)

	const tempRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__temperature').get()).data
	eq('温度写入最新值', tempRow.value, 28)
	const smokeRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__smoke').get()).data
	eq('烟雾写入最新值', smokeRow.value, 130)

	const labAlerts = (await fake.cloud.database().collection('alerts').get()).data
	eq('巴法云告警落库', labAlerts.length, 1)
	eq('巴法云告警级别', labAlerts[0].level, 'critical')

	const labAfter = (await fake.cloud.database().collection('systems').doc(lab._id).get()).data
	eq('系统游标已保存', labAfter.bemfa_last_unix, 1700000120)
	check('系统最近上报已更新', labAfter.last_report_at instanceof Date, typeof labAfter.last_report_at)

	const second = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('同一消息不重复处理', second.applied, 0)

	latest = {
		msg: JSON.stringify({ temperature: 29, smoke: 140 }),
		unix: 1700000180,
		online: true
	}
	const third = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('新消息应用 1 条', third.applied, 1)
	const tempRow2 = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__temperature').get()).data
	eq('温度更新到新值', tempRow2.value, 29)

	// 环境主题：短 key t/h/s 映射到温度/湿度/烟雾
	envLatest = { msg: JSON.stringify({ t: 31, h: 45, s: 40, a: 0 }), unix: 1700000200, online: true }
	await bemfa.main({ action: 'sync', systemId: lab._id })
	const tempRow3 = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__temperature').get()).data
	eq('短 key t 映射到 temperature', tempRow3.value, 31)
	const humidityRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__humidity').get()).data
	eq('短 key h 映射到 humidity', humidityRow.value, 45)
	const smokeRow3 = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__smoke').get()).data
	eq('短 key s 映射到 smoke', smokeRow3.value, 40)
	const smokeAlarmRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__smoke_alarm').get()).data
	eq('短 key a 映射到 smoke_alarm', smokeAlarmRow.value, false)

	eventLatest = { msg: JSON.stringify({ count: 3, source: 'remote' }), unix: 1700000500, online: true }
	const ev = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('报警事件同步成功', ev.events, 1)
	const alarmAlerts = (await fake.cloud.database().collection('alerts').get()).data.filter((a) => a.type === 'alarm')
	eq('报警事件写入 alerts', alarmAlerts.length, 1)
	check('报警记录包含次数', /第 3 次/.test(alarmAlerts[0].message), alarmAlerts[0].message)

	airLatest = { msg: JSON.stringify({ flame: true, air_quality: true, water_level: 37, air_level: 23, presence: true, distance: 436, fan_on: true }), unix: 1700000600, online: true }
	const airSync = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('空气质量同步成功', airSync.air.added, true)
	const airRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__air_quality').get()).data
	eq('空气质量写入 sensor_data', airRow.value, true)
	const flameRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__flame').get()).data
	eq('火焰状态写入 sensor_data', flameRow.value, true)
	const levelRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__water_level').get()).data
	eq('水位数值写入 sensor_data', levelRow.value, 37)
	eq('水位单位是 %', levelRow.unit, '%')
	const airLevelRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__air_level').get()).data
	eq('空气质量指数写入 sensor_data', airLevelRow.value, 23)
	const presenceRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__presence').get()).data
	eq('人体存在写入 sensor_data', presenceRow.value, true)
	const distanceRow = (await fake.cloud.database().collection('sensor_data').doc(lab._id + '__distance').get()).data
	eq('人体距离写入 sensor_data', distanceRow.value, 436)
	eq('距离单位是 cm', distanceRow.unit, 'cm')
	const labSensors = (await fake.cloud.database().collection('systems').doc(lab._id).get()).data.sensors
	check('自动补上空气质量传感器', labSensors.some((item) => item.key === 'air_quality'))
	check('自动补上火焰传感器', labSensors.some((item) => item.key === 'flame'))
	check('自动补上水位传感器', labSensors.some((item) => item.key === 'water_level' && item.unit === '%'))
	check('自动补上空气质量指数传感器', labSensors.some((item) => item.key === 'air_level'))
	check('自动补上人体存在传感器', labSensors.some((item) => item.key === 'presence'))
	check('自动补上人体距离传感器', labSensors.some((item) => item.key === 'distance' && item.unit === 'cm'))
	const labDoc = (await fake.cloud.database().collection('systems').doc(lab._id).get()).data
	check('趋势历史写入 sensor_history', Array.isArray(labDoc.sensor_history) && labDoc.sensor_history.length >= 1)
	eq('风扇状态写入隐藏字段', labDoc.fan_on, true)
	check('趋势点包含空气质量指数', labDoc.sensor_history[labDoc.sensor_history.length - 1].a === 23)

	latest = { msg: 'on#', unix: 1700000240, online: true }
	const bad = await bemfa.main({ action: 'sync', systemId: lab._id })
	eq('非 JSON 消息不写入', bad.applied, 0)
	check('非 JSON 给出提示', /JSON/.test(bad.error || ''), bad)

	const noTopic = await system.main({ action: 'create', payload: { name: '无主题', sensors: [{ key: 'temp', label: '温度' }] } })
	const noTopicSync = await bemfa.main({ action: 'sync', systemId: noTopic.system._id })
	eq('未配置主题返回 NO_TOPIC', noTopicSync.code, 'NO_TOPIC')

	fake.state.openid = 'openid-bob'
	const forbiddenSync = await bemfa.main({ action: 'sync', systemId: lab._id })
	check('不能同步他人系统', forbiddenSync.ok === false && /没有权限/.test(forbiddenSync.error), forbiddenSync)
	fake.state.openid = 'openid-alice'

	// 关掉 autopilot：定时同步会主动发 emotion/text 两条 ctrl 消息，会影响下面控制指令的发布计数与 40004 注入
	await fake.cloud.database().collection('systems').doc(lab._id).update({ data: { autopilot_enabled: false } })

	const timerSync = await bemfa.main({ Type: 'Timer', TriggerName: 'bemfaSync' })
	eq('定时触发同步成功', timerSync.ok, true)
	check('定时触发扫到配了主题的系统', timerSync.count >= 1, timerSync)

	const cmd = await bemfa.main({ action: 'command', systemId: lab._id, controlKey: 'fan', value: 1 })
	eq('控制指令下发成功', cmd.ok, true)
	eq('首次失败后自动建命令主题', createCalls, 1)
	eq('发布次数 2', publishCalls.length, 2)
	eq('发布到控制主题', publishCalls[1].topic, 'lab001ctrl')
	eq('指令值归一化为布尔', JSON.parse(publishCalls[1].msg).value, true)
	eq('风扇控制走 MQTT', publishCalls[1].type, 1)

	const alarmCmd = await bemfa.main({ action: 'command', systemId: lab._id, controlKey: 'alarm', value: 'trigger' })
	eq('报警指令下发成功', alarmCmd.ok, true)
	eq('报警走 MQTT 专主题', publishCalls[2].topic, 'lab001alarm')
	eq('报警主题类型为 MQTT', publishCalls[2].type, 1)

	const share = await system.main({ action: 'createShare', systemId: lab._id })
	eq('分享码生成成功', share.ok, true)
	check('分享码格式 6 位', /^[A-Z2-9]{6}$/.test(share.code), share.code)

	const shared = await system.main({ action: 'getShared', code: share.code })
	eq('访客读取共享系统', shared.system.name, '实验室')
	check('共享系统不含密钥', shared.system.access_key === undefined, shared.system)

	const sharedCmd = await system.main({ action: 'controlShared', code: share.code, controlKey: 'alarm', command: { value: 'trigger' } })
	eq('访客控制成功', sharedCmd.ok, true)

	const sharedPub = await bemfa.main({ action: 'commandShared', code: share.code, controlKey: 'alarm', value: 'trigger' })
	eq('访客指令发布成功', sharedPub.ok, true)

	await system.main({ action: 'disableShare', systemId: lab._id })
	const closed = await system.main({ action: 'getShared', code: share.code })
	eq('关闭后分享码失效', closed.code, 'SHARE_NOT_FOUND')

	const badCmd = await bemfa.main({ action: 'command', systemId: lab._id, controlKey: 'nope', value: 1 })
	eq('未知控制项被拒', badCmd.code, 'UNKNOWN_CONTROL')

	const camSys = (await system.main({ action: 'create', payload: { name: '摄像头测试', sensors: [{ key: 'temperature', label: '温度' }], camera_topic: 'cam001' } })).system
	latest = { msg: 'https://example.com/snap.jpg', unix: 1700000300, online: true }
	const cam = await bemfa.main({ action: 'camera', systemId: camSys._id })
	eq('摄像头 URL 同步成功', cam.url, 'https://example.com/snap.jpg')
	const camAfter = (await fake.cloud.database().collection('systems').doc(camSys._id).get()).data
	eq('摄像头 URL 落库', camAfter.camera_url, 'https://example.com/snap.jpg')

	latest = { msg: 'online', unix: 1700000360, online: true }
	const camText = await bemfa.main({ action: 'camera', systemId: camSys._id })
	eq('摄像头文字状态落库', camText.text, 'online')

	const imageCam = (await system.main({ action: 'create', payload: { name: '图云摄像头', sensors: [{ key: 'temperature', label: '温度' }], camera_topic: 'cam01' } })).system
	imageLatest = { url: 'https://img2.bemfa.com/test.jpg', time: '2026-11-08 22:00:00', id: 1 }
	const img = await bemfa.main({ action: 'camera', systemId: imageCam._id })
	eq('图云图片 URL 同步成功', img.url, 'https://img2.bemfa.com/test.jpg')
	eq('图云来源标记', img.source, 'image')

	const setCam = await system.main({ action: 'setCamera', systemId: camSys._id, topic: 'cam002', type: 3 })
	eq('摄像头主题配置成功', setCam.ok, true)
	eq('摄像头协议保存为 TCP', setCam.type, 3)

	bemfaServer.close()

	console.log('\n云函数：' + passed + ' 通过, ' + failed + ' 失败')
	process.exit(failed ? 1 : 0)
}

run().catch((error) => {
	console.error('测试崩溃', error)
	process.exit(2)
})
