/**
 * 客户端纯函数测试（不需要云环境）
 *
 * run.js 会把 utils/*.js 复制到临时目录并补一个 {"type":"module"} 的 package.json，
 * 再执行本文件，这样小程序源码不需要为 Node 做任何妥协。
 */
import { toTimestamp, formatPosture, formatSensorValue, isFreshEntry, formatRelativeTime, ONLINE_WINDOW_MS } from './utils/format.js'
import { extractJson, compactCode, normalizeSensors, normalizeControls, analyzeSystemCode } from './utils/analyzer.js'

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

const sample = new Date('2026-10-22T10:57:00.123Z')

// 时间解析：云开发返回 Date，也可能返回字符串
eq('Date 对象', toTimestamp(sample), sample.getTime())
eq('13 位毫秒字符串', toTimestamp('1792666620123'), 1792666620123)
eq('10 位秒字符串', toTimestamp('1792666620'), 1792666620000)
eq('ISO 字符串', toTimestamp('2026-10-22T10:57:00.123Z'), sample.getTime())
eq('空格分隔格式', toTimestamp('2026-10-22 10:57:00') > 0, true)
eq('空值', toTimestamp(''), 0)
eq('非法值', toTimestamp('abc'), 0)

// 展示层
eq('数值四舍五入', formatSensorValue({ value: 25.678 }, { type: 'number' }), '25.68')
eq('布尔显示', formatSensorValue({ value: true }, { type: 'boolean' }), '开')
eq('无数据显示', formatSensorValue(undefined), '--')
eq('新鲜数据', isFreshEntry({ updated_at: new Date(), online: true }), true)
eq('过期数据', isFreshEntry({ updated_at: new Date(Date.now() - 10 * 60000), online: true }), false)
eq('在线窗口 90 秒', ONLINE_WINDOW_MS, 90000)
eq('相对时间（默认 now）', formatRelativeTime(Date.now() - 1000), '刚刚')
eq('相对时间（指定 now）', formatRelativeTime(Date.now() - 5000, Date.now()), '刚刚')

// 姿态
eq('姿态 站立', formatPosture('standing'), '站立')
eq('姿态 倒地', formatPosture('fallen'), '倒地')
eq('姿态 大小写不敏感', formatPosture('Lying'), '躺卧')
eq('姿态 未知值原样显示', formatPosture('kneeling'), 'kneeling')
eq('姿态 空值', formatPosture(''), '未知')
eq('posture 传感器走姿态格式化', formatSensorValue({ value: 'fallen' }, { key: 'posture', type: 'string' }), '倒地')

// 模型输出整理
eq('解析裸 JSON', extractJson('{"a":1}'), { a: 1 })
eq('解析 markdown 代码块', extractJson('```json\n{"a":1}\n```'), { a: 1 })
eq('解析带前后缀说明', extractJson('结果：{"a":1} 完毕'), { a: 1 })
eq('解析失败返回 null', extractJson('no json'), null)
check('超长代码被截断', compactCode('x'.repeat(20000)).length < 12500)

const sensors = normalizeSensors([{ key: 'Temp', label: '温度', type: 'weird' }, { key: 'temp', label: '温度2' }])
eq('sensor key 归一化', sensors[0].key, 'temp')
eq('sensor key 去重', sensors[1].key, 'temp_2')
eq('非法 type 兜底', sensors[0].type, 'number')

const controls = normalizeControls([{ key: 'fan', label: '风扇', type: 'slider', max: 5000 }])
eq('slider max 截断', controls[0].max, 1000)

// 非小程序环境调用分析应被拦截，而不是崩在 wx 上
try {
	await analyzeSystemCode('void setup(){}', 'a.ino')
	check('H5 环境应被拦截', false)
} catch (error) {
	eq('H5 环境错误码', error.code, 'UNSUPPORTED_PLATFORM')
}

console.log('\n客户端：' + passed + ' 通过, ' + failed + ' 失败')
process.exit(failed ? 1 : 0)
