<template>
	<view class="page">
		<!-- 顶部导航 -->
		<view class="header" :style="{ paddingTop: statusBarHeight + 'px' }">
			<view class="header-inner" :style="{ paddingRight: capsuleInset + 'px' }">
				<view class="back" hover-class="is-hover" @tap="goBack">
					<text class="back-arrow">‹</text>
				</view>
				<text class="header-title">{{ system.name || '系统详情' }}</text>
				<view class="header-right">
					<view class="status-dot" :class="statusState"></view>
				</view>
			</view>
		</view>

		<view class="content">
			<view v-if="loading" class="loading">
				<text>加载中…</text>
			</view>

			<view v-else-if="errorText" class="error-card">
				<text class="error-title">加载失败</text>
				<text class="error-desc">{{ errorText }}</text>
				<view class="error-btn" hover-class="is-hover" @tap="init">重新加载</view>
			</view>

			<template v-else>
				<!-- 未处理告警 -->
				<view v-if="hasUnackedAlert" class="alert-banner">
					<text class="alert-banner-ico">⚠️</text>
					<view class="alert-banner-text">
						<text class="alert-banner-title">有未处理的警告 · {{ riskForecast.label }}</text>
						<text class="alert-banner-desc">{{ riskForecast.shortText }}</text>
					</view>
				</view>

				<!-- AI 智能询问 -->
				<view v-if="aiAsk.visible" class="ai-mask">
					<view class="ai-card">
						<text class="ai-badge">AI 智能询问</text>
						<text class="ai-text">{{ aiAsk.text }}</text>
						<text class="ai-count">{{ aiAsk.countdown }} 秒后自动判断</text>
						<view class="ai-actions">
							<view class="ai-btn ghost" @tap="answerAI(false)">暂不开启</view>
							<view class="ai-btn primary" @tap="answerAI(true)">开启排风</view>
						</view>
					</view>
				</view>

				<!-- 概览 -->
				<view class="overview w-card">
					<view class="ov-top">
						<text class="ov-chip">{{ system.chip || 'MCU' }}</text>
						<text class="ov-desc">{{ system.description || '暂无描述' }}</text>
					</view>
					<view class="ov-stats">
						<view class="stat">
							<text class="stat-num">{{ sensors.length }}</text>
							<text class="stat-label">传感器</text>
						</view>
						<view class="stat">
							<text class="stat-num">{{ controls.length }}</text>
							<text class="stat-label">控制项</text>
						</view>
						<view class="stat">
							<text class="stat-num" :class="statusState">{{ statusText }}</text>
							<text class="stat-label">感知板</text>
						</view>
					</view>
					<view class="ov-foot">
						<text class="ov-time">最近上报：{{ lastReportText }}</text>
						<text class="ov-warn" v-if="lastReportTs && !isOnline">设备可能已离线</text>
					</view>
				</view>

				<!-- 音量控制 -->
				<view class="section">
					<text class="section-title">音量</text>
					<view class="volume-card w-card">
						<view class="volume-head">
							<view class="volume-left">
								<text class="volume-icon">{{ volume === 0 ? '🔇' : '🔊' }}</text>
								<view class="volume-text">
									<text class="volume-label">扬声器</text>
									<text class="volume-sub">{{ volume === 0 ? '已静音' : '滑动调节设备音量' }}</text>
								</view>
							</view>
							<text class="volume-value">{{ volume }}%</text>
						</view>
						<slider
							class="volume-slider"
							:value="volume"
							min="0"
							max="100"
							step="1"
							activeColor="#4da3ff"
							backgroundColor="rgba(255,255,255,0.18)"
							block-size="26"
							:disabled="volumeBusy"
							@changing="onVolumeChanging"
							@change="onVolumeChange"
						/>
						<view class="volume-actions">
							<view class="volume-btn" hover-class="is-hover" @tap="toggleMute">
								{{ volume === 0 ? '恢复音量' : '静音' }}
							</view>
							<text class="volume-hint">{{ volumeBusy ? '正在同步…' : '松手后同步到设备' }}</text>
						</view>
					</view>
				</view>

				<!-- 云台控制入口 -->
				<view class="section">
					<view class="observe-entry w-card" hover-class="is-hover" @tap="goObserve">
						<view class="observe-entry-left">
							<text class="observe-entry-ico">📷</text>
							<view class="observe-entry-text">
								<text class="observe-entry-title">云台控制</text>
								<text class="observe-entry-desc">云台是独立设备，状态进页后看；不经过云端</text>
							</view>
						</view>
						<text class="observe-entry-arrow">进入 ›</text>
					</view>
				</view>


				<view class="section">
					<text class="section-title">传感器数据</text>
					<view v-if="sensors.length === 0" class="nodata">
						<text class="nodata-text">这套系统还没有配置传感器</text>
					</view>
					<view class="sensor-grid" v-else>
						<view v-for="s in sensors" :key="s.key" class="sensor w-card">
							<view class="sensor-head">
								<text class="sensor-label">{{ s.label || s.key }}</text>
								<view class="live-dot" :class="sensorState(s)"></view>
							</view>
							<view class="sensor-body">
								<text class="sensor-value">{{ sensorValue(s) }}</text>
								<text class="sensor-unit" v-if="s.unit">{{ s.unit }}</text>
							</view>
						</view>
					</view>
				</view>

				<!-- 告警记录 -->
				<!-- 告警记录（含累计次数） -->
				<view class="section" v-if="alerts.length">
					<text class="section-title">警告记录 · 当前 {{ alertLevelText }} · 累计 {{ alarmCount }} 次</text>
					<view class="alert-list w-card">
						<view class="alert-item" v-for="alert in alerts" :key="alert._id">
							<view class="alert-main">
								<view class="alert-line">
									<text class="alert-level" :class="alert.level">{{ levelText(alert.level) }}</text>
									<text class="alert-msg">{{ alert.message }}</text>
								</view>
								<text class="alert-time">{{ alert.time }}</text>
							</view>
							<view v-if="!alert.acked" class="alert-ack" hover-class="is-hover" @tap="handleAck(alert)">确认</view>
							<text v-else class="alert-acked">已确认</text>
						</view>
					</view>
				</view>

				<!-- 风险预报 -->
				<view class="section">
					<text class="section-title">风险预报</text>
					<view class="forecast w-card" :class="'forecast-lv' + riskForecast.level">
						<view class="forecast-head">
							<text class="forecast-level">{{ riskForecast.label }}</text>
							<text class="forecast-title">{{ riskForecast.title }}</text>
						</view>
						<text class="forecast-text">{{ riskForecast.text }}</text>
						<text class="forecast-basis">依据：{{ riskForecast.basis }}</text>
					</view>
				</view>

				<!-- 趋势曲线 -->
				<view v-if="sensorHistory.length > 1" class="section">
					<text class="section-title">趋势（最近 {{ sensorHistory.length }} 次上报）</text>
					<view class="trend-card w-card">
						<canvas canvas-id="trendCanvas" id="trendCanvas" class="trend-canvas"></canvas>
						<view class="trend-legend">
							<text class="legend-air">● 空气质量指数</text>
							<text class="legend-water">● 水位 %</text>
						</view>
					</view>
				</view>

				<!-- 设备直控 -->
				<view class="section">
					<text class="section-title">设备直控</text>
					<view class="dev-panel w-card">
						<view class="dev-row">
							<text class="dev-label">顶部排风</text>
							<view class="dev-actions">
								<view class="dev-btn on" hover-class="is-hover" @tap="deviceCmd('fan', true, '顶部排风开')">开</view>
								<view class="dev-btn off" hover-class="is-hover" @tap="deviceCmd('fan', false, '顶部排风关')">关</view>
							</view>
						</view>
						<view class="dev-row">
							<text class="dev-label">声光报警</text>
							<view class="dev-actions">
								<view class="dev-btn on" hover-class="is-hover" @tap="deviceCmd('alarm', true, '声光报警响')">响</view>
								<view class="dev-btn off" hover-class="is-hover" @tap="deviceCmd('alarm', false, '声光报警停')">停</view>
							</view>
						</view>
						<view class="dev-row">
							<text class="dev-label">应急全关</text>
							<view class="dev-actions">
								<view class="dev-btn off" :class="{ disabled: oneKeyBusy }" hover-class="is-hover" @tap="oneKeyStop">{{ oneKeyBusy ? '执行中…' : '全关' }}</view>
							</view>
						</view>
						<view class="dev-hint">排风、声光由感知板直接控制；CH1~CH4 由离线语音板执行，演示时用声学指令联动（你好小宝 → 打开第X路）。</view>
						<text v-if="deviceReply" class="ai-reply">{{ deviceReply }}</text>
					</view>
				</view>

				<!-- AI 指令 -->
				<view class="section">
					<text class="section-title">AI 指令</text>
					<view class="ai-panel w-card">
						<view class="ai-compose">
							<textarea
								class="ai-input"
								:class="{ focused: aiFocused }"
								v-model="aiText"
								:disabled="aiBusy"
								maxlength="200"
								auto-height
								placeholder="例如：打开排风 / 打开第二路 / 现在温度多少"
								placeholder-class="input-placeholder"
								@focus="aiFocused = true"
								@blur="aiFocused = false"
							/>
							<view class="ai-meta"><text class="ai-count">{{ aiText.length }}/200</text></view>
						</view>
						<view class="ai-send" :class="{ disabled: !aiText || aiBusy }" hover-class="is-hover" @tap="sendAiCommand">
							{{ aiBusy ? '思考中…' : '发送' }}
						</view>
						<text v-if="aiReply" class="ai-reply">{{ aiReply }}</text>
					</view>
				</view>

				<!-- 现场语音（只播板载预录音频，不依赖电脑） -->
				<view class="section">
					<text class="section-title">现场语音</text>
					<view class="ai-panel w-card">
						<text class="demo-hint">设备只能播放板载预录音频，不需要电脑、断网也能出声。</text>
						<view class="demo-row">
							<view class="demo-btn" hover-class="is-hover" @tap="playAllVoices">全部播一遍（6 段）</view>
						</view>
						<text class="demo-hint" style="margin-top:16rpx">一键演示（不用打火机/吹气/浇水，各 12 秒）</text>
						<text v-if="sceneReply" class="ai-reply" style="margin-top:12rpx">{{ sceneReply }}</text>
						<view class="demo-row" style="justify-content:space-between;gap:10rpx;flex-wrap:wrap">
							<view class="scene-btn" hover-class="is-hover" @tap="playScene(1)">正常</view>
							<view class="scene-btn" hover-class="is-hover" @tap="playScene(4)">火焰</view>
							<!-- 烟雾场景（s5）2026-11-27 晚拍板不上台：按钮先隐藏，固件里的 s5 代码保留，随时可恢复 -->
							<view class="scene-btn" hover-class="is-hover" @tap="playScene(2)">空气差</view>
							<view class="scene-btn" hover-class="is-hover" @tap="playScene(3)">积水</view>
						</view>
					</view>
				</view>

				<!-- 更多（分享 / 日志 / 删除）默认收起 -->
				<view class="section">
					<view class="more-toggle" hover-class="is-hover" @tap="showMore = !showMore">{{ showMore ? "收起更多操作 ▲" : "更多操作 ▼" }}</view>
				</view>

				<!-- 分享给他人 -->
				<view class="section" v-if="showMore">
					<text class="section-title">分享给他人</text>
					<view class="source w-card">
						<view v-if="shareCode" class="share-code-row">
							<text class="share-code">{{ shareCode }}</text>
							<view class="source-btn" hover-class="is-hover" @tap="copyShareCode">复制</view>
						</view>
						<view class="source-actions">
							<view class="source-btn primary" hover-class="is-hover" @tap="createShareCode">{{ shareBusy ? '处理中…' : (shareCode ? '重新生成' : '生成分享码') }}</view>
							<view v-if="shareCode" class="source-btn" hover-class="is-hover" @tap="disableShareCode">关闭分享</view>
						</view>
						<text class="source-hint">{{ shareStatusText }}</text>
					</view>
				</view>

				<!-- 最近操作 -->
				<view class="section" v-if="showMore && logs.length">
					<text class="section-title">最近操作</text>
					<view class="log-list w-card">
						<view class="log-item" v-for="log in logs" :key="log.id">
							<view class="log-main">
								<text class="log-label">{{ log.label }}</text>
								<text class="log-value">{{ log.value }}</text>
							</view>
							<text class="log-time">{{ log.time }}</text>
						</view>
					</view>
				</view>

				<!-- 删除 -->
				<view class="danger-zone" v-if="showMore">
					<view class="delete-btn" hover-class="is-hover" @tap="confirmDelete">删除该系统</view>
				</view>

				<view class="list-bottom"></view>
			</template>
		</view>
	</view>
</template>

<script>
	import { getSystem, listSensorData, listControlLogs, listAlerts, ackAlert, sendControl, sendDeviceCommand, deleteSystem, setBemfaSource, syncBemfa, createShare, disableShare } from '../../utils/api.js'
	import { aiChat } from '../../utils/analyzer.js'
	import { getDeviceEndpoint } from '../../utils/cloud.js'
	import {
		ONLINE_WINDOW_MS,
		describeError,
		formatRelativeTime,
		formatSensorValue,
		getCapsuleInset,
		getStatusBarHeight,
		isFreshEntry,
		toTimestamp
	} from '../../utils/format.js'

	const POLL_INTERVAL = 5000

	export default {
		data() {
			return {
				statusBarHeight: getStatusBarHeight(),
				capsuleInset: getCapsuleInset(),
				accentColor: '#4da3ff',
				systemId: '',
				system: {},
				sensors: [],
				sensorHistory: [],
				aiAsk: { visible: false, level: 0, text: '', countdown: 0 },
				aiText: '',
				oneKeyBusy: false,
				aiReply: '',
				screenText: '',
				showMore: false,
				deviceReply: '',
				sceneReply: '',
				sceneBusy: false,
				sceneTimer: null,
				aiBusy: false,
				aiFocused: false,
				volume: 70,          // 与设备出厂默认一致（audio_codec.h output_volume_ = 70）
				volumeBeforeMute: 70,
				volumeBusy: false,
				aiAskTimer: null,
				lastAiAskAt: 0,
				controls: [],
				sensorMap: {},
				controlState: {},
				lastReportTs: 0,
				lastSyncAt: 0,
				logs: [],
				alerts: [],
				acking: false,
				bemfaTopic: '',
				bemfaType: 1,
				bemfaSaving: false,
				bemfaSyncing: false,
				shareCode: '',
				shareMode: '',
				shareBusy: false,
				showAccess: false,
				loading: true,
				initialized: false,
				errorText: '',
				timer: null,
				alarmTimer: null,
				alarmPolling: false
			}
		},
		computed: {
			isOnline() {
				return this.lastReportTs > 0 && this.lastSyncAt - this.lastReportTs <= ONLINE_WINDOW_MS
			},
			statusState() {
				if (this.isOnline) return 'on'
				return this.lastReportTs ? 'off' : 'unknown'
			},
			statusText() {
				// 这里只代表感知板上报的数据是否新鲜；云台是独立设备，不经过云端，不能在这里判断
				if (this.isOnline) return '在线'
				return this.lastReportTs ? '离线' : '无数据'
			},
			lastReportText() {
				// 传入 lastSyncAt：轮询更新它时，“几分钟前”也会跟着刷新
				return this.lastReportTs ? formatRelativeTime(this.lastReportTs, this.lastSyncAt) : '暂无上报'
			},
			reportEndpoint() {
				const base = getDeviceEndpoint()
				return base ? base + '?action=report' : '尚未配置 DEVICE_ENDPOINT（见 utils/cloud.js）'
			},
			reportCommandEndpoint() {
				const base = getDeviceEndpoint()
				return base ? base + '?action=commands' : '尚未配置 DEVICE_ENDPOINT（见 utils/cloud.js）'
			},
			reportSample() {
				const key = this.system.access_key || 'YOUR_ACCESS_KEY'
				return '{"key":"' + key + '","readings":[{"key":"temperature","value":25.6}]}'
			},
			riskForecast() {
				const num = (key) => {
					const item = this.sensorMap[key]
					const n = item && item.value !== undefined ? Number(item.value) : NaN
					return Number.isFinite(n) ? n : null
				}
				const bool = (key) => {
					const item = this.sensorMap[key]
					if (!item) return false
					return item.value === true || item.value === 1 || item.value === '1' || item.value === 'true'
				}
				const temp = num('temperature')
				const hum = num('humidity')
				const smoke = num('smoke')
				const air = num('air_level')
				const water = num('water_level')
				const flame = bool('flame')

				// 空气/水位趋势：最近几次上报在升高，就提高预报等级
				let rising = false
				const hist = (this.sensorHistory || []).slice(-6)
				if (hist.length >= 3) {
					const first = hist[0]
					const last = hist[hist.length - 1]
					if (typeof first.a === 'number' && typeof last.a === 'number' && last.a - first.a >= 4) rising = true
					if (typeof first.w === 'number' && typeof last.w === 'number' && last.w - first.w >= 6) rising = true
				}

				let level = 3
				let title = '环境平稳'
				let text = '未来 10 分钟风险较低，保持正常巡检即可。'
				if (flame || (smoke !== null && smoke >= 2000) || (air !== null && air >= 80) || (water !== null && water >= 90)) {
					level = 1
					title = 'Ⅰ级警告 · 紧急'
					text = '已出现明火/高浓度烟雾/高风险环境，请立即断电、排风并确认现场。'
				} else if (rising || (temp !== null && temp >= 30) || (smoke !== null && smoke >= 1000) || (air !== null && air >= 60) || (water !== null && water >= 70)) {
					level = 2
					title = 'Ⅱ级警告 · 较高'
					text = '风险正在上升，建议提前开排风、远程查看摄像头，并准备现场处置。'
				}

				const parts = []
				if (temp !== null) parts.push('温度 ' + temp.toFixed(1) + '℃')
				if (hum !== null) parts.push('湿度 ' + Math.round(hum) + '%')
				if (smoke !== null) parts.push('烟雾 ' + Math.round(smoke))
				if (air !== null) parts.push('空气 ' + Math.round(air))
				if (water !== null) parts.push('水位 ' + Math.round(water) + '%')
				if (rising) parts.push('趋势上升')
				const basis = parts.length ? parts.join(' · ') : '暂无传感器数据'
				const shortText = level === 1
					? '当前为 Ⅰ 级紧急，请立即处置'
					: level === 2
						? '当前为 Ⅱ 级较高，建议提前排风'
						: '当前为 Ⅲ 级提示，环境平稳'
				return { level, label: '预报 ' + (level === 1 ? 'Ⅰ级' : level === 2 ? 'Ⅱ级' : 'Ⅲ级'), title, text, basis, shortText }
			},
			alertLevelText() {
				const latest = (this.alerts || []).find((item) => !item.acked) || (this.alerts || [])[0]
				if (!latest) return 'Ⅲ级 提示'
				if (latest.level === 'critical') return 'Ⅰ级 紧急'
				if (latest.level === 'warn') return 'Ⅱ级 较高'
				return 'Ⅲ级 提示'
			},
			hasUnackedAlert() {
				return this.alerts.some((item) => !item.acked)
			},
			bemfaStatusText() {
				if (!this.system.bemfa_topic) return '尚未配置。设备把数据发到巴法云主题后，这里同步一次就能进小程序。'
				const ts = Number(this.system.bemfa_last_unix) * 1000
				const protocol = Number(this.system.bemfa_type) === 3 ? 'TCP' : 'MQTT'
				return protocol + ' · 主题 ' + this.system.bemfa_topic + ' · 上次同步 ' + (ts ? formatRelativeTime(ts) : '从未')
			},
			alarmAlerts() {
				return (this.alerts || []).filter((item) => item && item.type === 'alarm')
			},
			alarmCount() {
				const latest = this.alarmAlerts[0]
				return latest && latest.count ? latest.count : 0
			},
			lastAlarmText() {
				const latest = this.alarmAlerts[0]
				return latest ? formatRelativeTime(latest.created_at) : '—'
			},
			shareStatusText() {
				if (!this.shareCode) return '未开启。生成后，对方在首页输入 6 位分享码即可查看你的系统。'
				return '已开启（' + (this.shareMode === 'control' ? '可控制报警' : '只读') + '）· 对方在首页输入分享码'
			},
		},
		onLoad(query) {
			const id = query && query.id ? decodeURIComponent(query.id) : ''
			this.systemId = id
			if (id) {
				const saved = uni.getStorageSync('wilnis_volume_' + id)
				if (saved !== '' && saved !== null && saved !== undefined) {
					const n = Number(saved)
					if (!Number.isNaN(n)) this.volume = Math.max(0, Math.min(100, n))
				}
				if (this.volume > 0) this.volumeBeforeMute = this.volume
			}
			if (!id) {
				this.loading = false
				this.errorText = '缺少系统 ID，请从首页进入'
				return
			}
			this.init()
		},
		onShow() {
			if (!this.initialized) return
			this.refreshSensorData()
			this.startPolling()
		},
		onHide() {
			/* 页面隐藏时 15 秒倒计时会冻结、弹窗却还在；直接取消这次询问，回来不会看到卡死的弹窗 */
			if (this.aiAsk && this.aiAsk.visible) {
				if (this.aiAskTimer) {
					clearInterval(this.aiAskTimer)
					this.aiAskTimer = null
				}
				this.aiAsk = { ...this.aiAsk, visible: false, countdown: 15 }
			}
			this.stopPolling()
		},
		onUnload() {
			this.stopPolling()
		},
		onPullDownRefresh() {
			this.refresh().finally(() => uni.stopPullDownRefresh())
		},
		methods: {
			async init() {
				this.loading = true
				this.errorText = ''
				try {
					const system = await getSystem(this.systemId)
					if (!system) {
						this.errorText = '系统不存在或已被删除'
						uni.showToast({ title: '系统不存在', icon: 'none' })
						return
					}
					this.system = system
					this.bemfaTopic = system.bemfa_topic || ''
					this.bemfaType = Number(system.bemfa_type) === 3 ? 3 : 1
					this.shareCode = system.share_code || ''
					this.shareMode = system.share_mode || ''
					this.sensorHistory = system.sensorHistory || []
					this.sensors = Array.isArray(system.sensors) ? system.sensors : []
					this.controls = Array.isArray(system.controls) ? system.controls : []
					this.resetControlState()
					this.applyFanState(system.fanOn)
					await this.refresh()
					this.initialized = true
					this.startPolling()
					// 配了巴法云主题的系统，进详情页自动拉一次，用户不用手动点
					this.syncBemfaSilent()
				} catch (e) {
					console.error('[detail] init failed', e)
					this.errorText = describeError(e)
				} finally {
					this.loading = false
				}
			},
			async refresh() {
				await Promise.all([this.refreshSensorData(), this.refreshLogs(), this.refreshAlerts()])
			},
			async refreshSensorData() {
				try {
					const rows = await listSensorData(this.systemId)
					const map = {}
					let latest = 0
					rows.forEach((row) => {
						if (!row || !row.key) return
						map[row.key] = row
						const ts = toTimestamp(row.updated_at)
						if (ts > latest) latest = ts
					})
					this.sensorMap = map
					this.lastReportTs = latest
					this.recordHistory()
					this.maybeAskAI()
				} catch (e) {
					console.warn('[detail] sensor data unavailable', describeError(e))
				} finally {
					// 每次轮询都更新，保证“几分钟前”和在线判断会跟着走
					this.lastSyncAt = Date.now()
					this.$nextTick(() => this.drawTrend())
				}
			},
			async refreshLogs() {
				try {
					const rows = await listControlLogs(this.systemId, 5)
					this.logs = (rows || []).map((row, index) => ({
						id: row._id || 'log-' + index,
						label: row.control_key || '未知控制项',
						value: this.formatCommand(row.command),
						time: formatRelativeTime(row.created_at)
					}))
				} catch (e) {
					// 数据表尚未就绪时静默隐藏该模块
					this.logs = []
				}
			},
			async refreshAlerts() {
				try {
					const rows = await listAlerts(this.systemId, 5)
					this.alerts = (rows || []).map((row) => Object.assign({}, row, {
						time: formatRelativeTime(row.created_at)
					}))
				} catch (e) {
					// 告警表还没建好时不影响其它模块
					this.alerts = []
				}
			},
			levelText(level) {
				if (level === 'critical') return '紧急'
				if (level === 'warn') return '提醒'
				return '记录'
			},
			async handleAck(alert) {
				if (this.acking || !alert || alert.acked) return
				this.acking = true
				try {
					await ackAlert(alert._id)
					alert.acked = true
					await this.refreshAlerts()
					uni.showToast({ title: '已确认', icon: 'none' })
				} catch (error) {
					console.error('[detail] ack failed', error)
					uni.showToast({ title: '确认失败', icon: 'none' })
				} finally {
					this.acking = false
				}
			},
			async saveBemfa() {
				if (this.bemfaSaving) return
				const topic = this.bemfaTopic.trim()
				if (topic && !/^[A-Za-z0-9]{1,64}$/.test(topic)) {
					uni.showToast({ title: '主题只能包含字母和数字', icon: 'none' })
					return
				}
				this.bemfaSaving = true
				try {
					await setBemfaSource(this.systemId, topic, this.bemfaType)
					this.system.bemfa_topic = topic
					this.system.bemfa_type = this.bemfaType
					this.system.bemfa_last_unix = 0
					uni.showToast({ title: topic ? '已保存' : '已断开', icon: 'none' })
				} catch (error) {
					console.error('[detail] save bemfa failed', error)
					uni.showModal({ title: '保存失败', content: describeError(error), showCancel: false })
				} finally {
					this.bemfaSaving = false
				}
			},
			async syncNow() {
				if (this.bemfaSyncing) return
				if (!this.system.bemfa_topic) {
					uni.showToast({ title: '请先配置主题', icon: 'none' })
					return
				}
				this.bemfaSyncing = true
				try {
					const result = await syncBemfa(this.systemId)
					if (result.lastUnix) this.system.bemfa_last_unix = result.lastUnix
					if (result.air) this.applyFanState(result.air.fanOn)
					if (result.env && result.env.added) await this.reloadSystem()
					await this.refreshSensorData()
					await this.refreshAlerts()
					uni.showToast({ title: '同步 ' + (result.applied || 0) + ' 条', icon: 'none' })
				} catch (error) {
					console.error('[detail] sync bemfa failed', error)
					uni.showModal({ title: '同步失败', content: describeError(error), showCancel: false })
				} finally {
					this.bemfaSyncing = false
				}
			},
			// 静默同步：进页面时自动拉一次，失败不打扰用户
			async syncBemfaSilent() {
				if (!this.system.bemfa_topic || this.bemfaSyncing) return
				this.bemfaSyncing = true
				try {
					const result = await syncBemfa(this.systemId)
					if (result.lastUnix) this.system.bemfa_last_unix = result.lastUnix
					if (result.air) this.applyFanState(result.air.fanOn)
					if (result.applied > 0) await this.refreshSensorData()
					if (result.events > 0) await this.refreshAlerts()
					if ((result.env && result.env.added) ||
						(result.air && (result.air.added || result.air.cleaned))) {
						await this.reloadSystem()
					}
				} catch (error) {
					console.warn('[detail] bemfa auto sync skipped', error && error.message)
				} finally {
					this.bemfaSyncing = false
				}
			},
			async createShareCode() {
				if (this.shareBusy) return
				this.shareBusy = true
				try {
					const result = await createShare(this.systemId, 'control')
					this.shareCode = result.code
					this.shareMode = result.mode
					this.system.share_code = result.code
					this.system.share_mode = result.mode
					uni.showToast({ title: '分享码已生成', icon: 'none' })
				} catch (error) {
					console.error('[detail] create share failed', error)
					uni.showModal({ title: '生成失败', content: describeError(error), showCancel: false })
				} finally {
					this.shareBusy = false
				}
			},
			async disableShareCode() {
				if (this.shareBusy) return
				this.shareBusy = true
				try {
					await disableShare(this.systemId)
					this.shareCode = ''
					this.shareMode = ''
					this.system.share_code = ''
					this.system.share_mode = ''
					uni.showToast({ title: '已关闭分享', icon: 'none' })
				} catch (error) {
					console.error('[detail] disable share failed', error)
					uni.showModal({ title: '关闭失败', content: describeError(error), showCancel: false })
				} finally {
					this.shareBusy = false
				}
			},
			copyShareCode() {
				if (!this.shareCode) return
				uni.setClipboardData({
					data: this.shareCode,
					success: () => uni.showToast({ title: '已复制', icon: 'none' })
				})
			},
			formatCommand(command) {
				if (command === null || command === undefined) return '—'
				let parsed = command
				if (typeof command === 'string') {
					try {
						parsed = JSON.parse(command)
					} catch (e) {
						return command
					}
				}
				if (parsed && typeof parsed === 'object' && parsed.value !== undefined) {
					const value = parsed.value
					if (typeof value === 'boolean') return value ? '开' : '关'
					return String(value)
				}
				return typeof parsed === 'string' ? parsed : JSON.stringify(parsed)
			},
			resetControlState() {
				const state = {}
				this.controls.forEach((c) => {
					if (c.type === 'slider') {
						state[c.key] = Number(c.default) || 0
					} else if (c.type === 'switch') {
						state[c.key] = c.default === true || c.default === 'on' || c.default === 1
					}
				})
				this.controlState = state
			},
			applyFanState(on) {
				if (typeof on !== 'boolean') return
				this.controlState = { ...this.controlState, fan: on }
			},
			sensorValue(sensor) {
				return formatSensorValue(this.sensorMap[sensor.key], sensor)
			},
			sensorState(sensor) {
				return isFreshEntry(this.sensorMap[sensor.key]) ? 'on' : 'off'
			},
			drawTrend() {
				const list = (this.sensorHistory || []).slice(-30)
				if (list.length < 2) return
				const info = uni.getSystemInfoSync()
				const w = info.windowWidth - 64
				const h = 180
				const ctx = uni.createCanvasContext('trendCanvas', this)
				ctx.clearRect(0, 0, w, h)
				ctx.setStrokeStyle('rgba(120, 140, 170, 0.18)')
				ctx.setLineWidth(1)
				for (let i = 0; i <= 4; i++) {
					const y = 16 + (h - 32) * i / 4
					ctx.beginPath()
					ctx.moveTo(10, y)
					ctx.lineTo(w - 10, y)
					ctx.stroke()
				}
				const drawLine = (key, color) => {
					const vals = list.map((point) => (typeof point[key] === 'number' ? point[key] : null))
					ctx.setStrokeStyle(color)
					ctx.setLineWidth(2)
					ctx.beginPath()
					let started = false
					vals.forEach((value, index) => {
						if (value === null) {
							started = false
							return
						}
						const x = 10 + (w - 20) * index / Math.max(1, vals.length - 1)
						const y = h - 16 - (h - 32) * Math.max(0, Math.min(100, value)) / 100
						if (!started) {
							ctx.moveTo(x, y)
							started = true
						} else {
							ctx.lineTo(x, y)
						}
					})
					ctx.stroke()
				}
				drawLine('a', '#4da3ff')
				drawLine('w', '#22c55e')
				ctx.draw()
			},
			sliderValue(control) {
				const value = Number(this.controlState[control.key])
				return isFinite(value) ? value : 0
			},
			sliderMax(control) {
				const max = Number(control.max)
				return isFinite(max) && max > 0 ? max : 100
			},
			startPolling() {
				this.stopPolling()
				this.timer = setInterval(() => this.refreshSensorData(), POLL_INTERVAL)
				// 报警事件单独慢轮询，打开详情页就能看到新记录
				this.alarmTimer = setInterval(() => this.pollAlarmEvents(), 15000)
			},
			stopPolling() {
				if (this.sceneTimer) {
					clearTimeout(this.sceneTimer)
					this.sceneTimer = null
				}
				if (this.aiAskTimer) {
					clearInterval(this.aiAskTimer)
					this.aiAskTimer = null
				}
				if (this.timer) {
					clearInterval(this.timer)
					this.timer = null
				}
				if (this.alarmTimer) {
					clearInterval(this.alarmTimer)
					this.alarmTimer = null
				}
			},
			async reloadSystem() {
				try {
					const system = await getSystem(this.systemId)
					this.system = system
					this.sensorHistory = system.sensorHistory || []
					this.sensors = Array.isArray(system.sensors) ? system.sensors : []
					this.applyFanState(system.fanOn)
					await this.refreshSensorData()
					this.$nextTick(() => this.drawTrend())
				} catch (error) {
					console.warn('[detail] reload system failed', error && error.message)
				}
			},
			async pollAlarmEvents() {
				if (!this.system.bemfa_topic || this.alarmPolling || this.bemfaSyncing) return
				this.alarmPolling = true
				try {
					const result = await syncBemfa(this.systemId)
					if (result.lastUnix) this.system.bemfa_last_unix = result.lastUnix
					if (result.air) this.applyFanState(result.air.fanOn)
					if (result.events > 0) await this.refreshAlerts()
					if ((result.env && result.env.added) ||
						(result.air && (result.air.added || result.air.cleaned))) {
						await this.reloadSystem()
					}
				} catch (error) {
					// 轮询失败静默，下一轮再试
				} finally {
					this.alarmPolling = false
				}
			},
			recordHistory() {
				const air = this.sensorMap.air_level
				const water = this.sensorMap.water_level
				/* 云端 sensor_history 的 t 是秒级 unix（latest.unix），这里必须用秒，
				   否则毫秒时间戳混进去后 dedupe 条件永远成立、同一个点会被反复追加 */
				const point = { t: Math.floor(Date.now() / 1000) }
				if (air && typeof air.value === 'number') point.a = air.value
				if (water && typeof water.value === 'number') point.w = water.value
				if (point.a === undefined && point.w === undefined) return
				const list = (this.sensorHistory || []).slice(-59)
				const last = list[list.length - 1]
				if (last && point.t - Number(last.t || 0) < 4000) return
				list.push(point)
				this.sensorHistory = list.slice(-60)
				this.$nextTick(() => this.drawTrend())
			},
			maybeAskAI() {
				if (this.aiAsk.visible) return
				if (Date.now() - this.lastAiAskAt < 60000) return
				const entry = this.sensorMap.air_level
				const level = entry && typeof entry.value === 'number' ? entry.value : 0
				if (level < 60) return
				const fan = this.controls.find((item) => item && (item.key === 'fan' || item.label === '排风'))
				if (!fan) return
				this.lastAiAskAt = Date.now()
				this.aiAsk = {
					visible: true,
					level,
					text: '检测到空气质量指数 ' + level + '，已超过 60。要开启排风吗？',
					countdown: 15
				}
				this.aiAskTimer = setInterval(() => {
					if (!this.aiAsk.visible) return
					const next = this.aiAsk.countdown - 1
					if (next <= 0) {
						this.answerAI(true, 'auto')
					} else {
						this.aiAsk = { ...this.aiAsk, countdown: next }
					}
				}, 1000)
			},
			async answerAI(on, reason) {
				if (this.aiAskTimer) {
					clearInterval(this.aiAskTimer)
					this.aiAskTimer = null
				}
				const level = this.aiAsk.level
				this.aiAsk = { visible: false, level: 0, text: '', countdown: 0 }
				const fan = this.controls.find((item) => item && (item.key === 'fan' || item.label === '排风'))
				if (!fan) return
				this.controlState = { ...this.controlState, [fan.key]: on }
				try {
					await this.sendCmd(fan, on)
					if (reason === 'auto') {
						uni.showToast({ title: '15 秒无人回答，AI 已自动' + (on ? '开启' : '关闭') + '排风', icon: 'none', duration: 2000 })
					}
				} catch (e) {
					// sendCmd 已提示失败
				}
			},
			parseAiAnswer(answer) {
				const raw = String(answer || '').trim()
				const candidates = [raw]
				const fenced = raw.replace(/^```[a-zA-Z]*\s*/, '').replace(/\s*```$/, '')
				if (fenced !== raw) candidates.push(fenced)
				const start = raw.indexOf('{')
				const end = raw.lastIndexOf('}')
				if (start >= 0 && end > start) candidates.push(raw.slice(start, end + 1))
				for (let i = 0; i < candidates.length; i += 1) {
					try {
						const parsed = JSON.parse(candidates[i])
						if (parsed && typeof parsed === 'object') {
							return {
								reply: String(parsed.reply || parsed.answer || '').trim() || raw,
								command: parsed.command && typeof parsed.command === 'object' ? parsed.command : null
							}
						}
					} catch (e) {
						// 继续试下一个候选
					}
				}
				return { reply: raw, command: null }
			},
			async deviceCmd(key, value, label) {
				/* 离线时不硬拦：云函数照样受理，设备一恢复就会执行；但要明确提示"可能没执行"，
				   不能假装成功（演示当天数据同步偶尔会慢半拍，硬拦会让按钮看起来像坏了）。 */
				this.deviceReply = '发送中：' + label
				try {
					await sendDeviceCommand(this.systemId, key, value)
					this.deviceReply = this.isOnline
						? ('已下发：' + label)
						: ('已下发：' + label + '，但设备可能离线' + this.offlineDetail() + '，若没反应先检查联网')
				} catch (e) {
					this.deviceReply = '失败：' + describeError(e)
				}
			},
			/* 离线时的补充说明：最后上报时间，便于判断是掉线还是没配好 */
			offlineDetail() {
				if (!this.lastReportTs) return '（还没有任何上报）'
				return '（最后上报 ' + formatRelativeTime(this.lastReportTs, this.lastSyncAt) + '）'
			},
			async sendScreenText() {
				const text = String(this.screenText || '').trim()
				if (!text) {
					this.deviceReply = '先输入屏幕文字'
					return
				}
				await this.deviceCmd('text', text.slice(0, 20), '屏幕字幕')
			},
			async oneKeyStop() {
				if (this.oneKeyBusy) return
				this.oneKeyBusy = true
				const online = this.isOnline
				this.deviceReply = '发送中：一键全关'
				try {
					await sendDeviceCommand(this.systemId, 'fan', 'off')
					await sendDeviceCommand(this.systemId, 'alarm', 'off')
					await sendDeviceCommand(this.systemId, 'relay_all', 'on')
					const msg = online
						? '已一键全关：排风、声光已停；离线板会播「你好小宝 → 全部关闭」并断开四路'
						: ('已一键全关下发，但设备可能离线' + this.offlineDetail() + '，请确认排风/报警真的停了')
					this.deviceReply = msg
					this.aiReply = msg
					uni.showToast({ title: online ? '已一键全关' : '设备离线，指令未确认', icon: 'none' })
				} catch (e) {
					const msg = '一键全关失败：' + (e.message || '网络或云函数异常')
					this.deviceReply = msg
					this.aiReply = msg
					uni.showToast({ title: '执行失败', icon: 'none' })
				} finally {
					this.oneKeyBusy = false
				}
			},
			async sendAiCommand() {
				const text = String(this.aiText || '').trim()
				if (!text || this.aiBusy) return
				this.aiBusy = true
				this.aiReply = ''
				try {
					// 应急总控：全部关闭（感知板关风扇/声光 + 声学桥让离线板一次断四路）
					/* 疑问句只做回答，不执行控制：否则「排风怎么样」会默认开排风、
					   「全部关了吗」会真的去全关（火焰场景下还能把排风打开，违反硬约束）。 */
					const isQuestion = /[?？]|吗|呢|怎么样|多少|状态|情况|开没开|关没关|还在|是不是/.test(text)
					if (!isQuestion && /(全部|所有|全|紧急|总).*(关闭|关|关掉|停|断电)|全关|紧急停止/.test(text)) {
						await sendDeviceCommand(this.systemId, 'fan', 'off')
						await sendDeviceCommand(this.systemId, 'alarm', 'off')
						await sendDeviceCommand(this.systemId, 'relay_all', 'on')
						this.aiReply = '已一键全关：排风、声光、四路继电器（离线板会播「你好小宝 → 全部关闭」）'
						return
					}
					if (!isQuestion && /(全部|所有|全|紧急|总).*(打开|开|开启)|全开/.test(text)) {
						await sendDeviceCommand(this.systemId, 'fan', 'on')
						this.aiReply = '已打开排风（CH1~CH4 由离线语音板独立控制）'
						return
					}

					// 本地直控：只控感知板自己的排风（GPIO47）和声光（GPIO38）
					// 灯/继电器属于离线语音板，四体隔离后不再由小程序控制
					const wantsOff = /(关闭|关|灭|停)/.test(text)
					const wantsOn = /(打开|开|亮|开启)/.test(text)
					// 第几路继电器（离线板的 CH1~CH4）：通过声学桥让离线板动作
					const relayIntent = isQuestion ? null : text.match(/([1-4一二三四])\s*路/)
					if (relayIntent) {
						const map = { '一': 1, '二': 2, '三': 3, '四': 4, '1': 1, '2': 2, '3': 3, '4': 4 }
						const ch = map[relayIntent[1]] || 1
						const relayOff = /(关闭|关掉|关|断开|停)/.test(text)
						await sendDeviceCommand(this.systemId, 'relay' + ch, relayOff ? 'off' : 'on')
						this.aiReply = '已让设备播报声学指令：' + (relayOff ? '关闭' : '打开') + '第' + this.relayIntToCn(ch) + '路（离线板会跟着动作）'
						return
					}

					if (/(灯|light)/.test(text)) {
						this.aiReply = '灯由离线语音板独立控制：对板子说「小宝，打开第四路」，或在这里说「打开第四路」'
						return
					}

					if (!isQuestion && /(风扇|排风)/.test(text)) {
						/* 必须同时有明确的开关词，避免"排风"两个字就默认开排风 */
						if (wantsOff || wantsOn) {
							await sendDeviceCommand(this.systemId, 'fan', wantsOff ? false : true)
							this.aiReply = '已' + (wantsOff ? '关闭' : '打开') + '顶部排风'
							return
						}
					}

					const wantsSpeak = /(说出来|播报|读一下|念一下|用嘴|语音回答|说一句|让.*说|用.*说|(?:说|播报|读|念)[：:])/.test(text)
					const volumeIntent = /(音量|声音|大声|小声|响一点|轻一点|高一点|低一点|调高|调低|静音)/.test(text)

					// 音量/响度指令：不能说成自我介绍
					if (!isQuestion && volumeIntent && !wantsSpeak) {
						const number = text.match(/(\d{1,3})/)
						let level = 60
						if (number) {
							level = Math.max(0, Math.min(100, parseInt(number[1], 10)))
						} else if (/静音|关闭声音|别出声/.test(text)) {
							level = 0
						} else if (/最大|最高|最响/.test(text)) {
							level = 100
						} else if (/高|大|响/.test(text)) {
							level = 75
						} else if (/低|小|轻/.test(text)) {
							level = 40
						}
						await sendDeviceCommand(this.systemId, 'volume', level)
						this.volume = level
						uni.setStorageSync('wilnis_volume_' + this.systemId, level)
						this.aiReply = '音量已调到 ' + level
						return
					}

					const readings = (this.sensors || []).map((sensor) => {
						const entry = this.sensorMap[sensor.key]
						if (!entry) return null
						const value = entry.value
						if (value === null || value === undefined || value === '') return null
						return (sensor.label || sensor.key) + '=' + value + (sensor.unit ? sensor.unit : '')
					}).filter(Boolean).join('；')
					const controls = (this.controls || []).map((item) => (item.label || item.key) + '(' + item.key + ',' + item.type + ')').join('；')
					const systemPrompt = [
						'你是实验室监控系统的 AI 管家，可以回答传感器问题并控制设备。',
						'只输出一个 JSON 对象，不要 markdown：{"reply":"给用户看的中文回答","command":{"key":"控制项key","value":true/false或具体值}|null}',
						'可用控制项：' + (controls || '无') + '。',
						'另外可以控制设备硬件（command.key 直接用这些 key）：',
						'- fan：排风 true/false；alarm：声光报警 true/false；',
						'- relay1 ~ relay4：第 1~4 路继电器 on/off（通过声学指令控制离线板）；',
						'- volume：音量，value 0~100；',
						'- demo：播放设备预录语音；',
						'注意：本设备没有屏幕，不要再输出 emotion 或 text 指令；灯（CH4 指示灯）和 CH1~CH4 都由离线语音板执行，小程序只能通过声学桥触发「打开第X路」，不能直接驱动。',
							'没有控制意图时 command 必须为 null。不要编造传感器数据，只使用用户提供的读数。'
					].join('\n')
					const userPrompt = '当前传感器：' + (readings || '暂无数据') + '\n用户指令：' + text
					const answer = await aiChat([
						{ role: 'system', content: systemPrompt },
						{ role: 'user', content: userPrompt }
					])
					const parsed = this.parseAiAnswer(answer)
					this.aiReply = parsed.reply || '（AI 没有返回内容）'
					if (parsed.command && parsed.command.key) {
						const key = String(parsed.command.key)
						let value = parsed.command.value
						// relay1~relay4 走 sendDeviceCommand，值统一成 on/off（云函数白名单只认这两个）
						if (/^relay[1-4]$/.test(key)) {
							value = (value === true || value === 1 || value === '1' || value === 'on' || value === '开') ? 'on' : 'off'
						}
						const virtual = /^(emotion|text|message|volume|demo|fan|alarm|relay[1-4]|relay_all)$/.test(key)
						if (virtual) {
							await sendDeviceCommand(this.systemId, key, value)
							uni.showToast({ title: '硬件指令已下发', icon: 'none', duration: 1200 })
						} else {
							const control = (this.controls || []).find((item) => item && item.key === key)
							if (control) {
								let next = value
								if (control.type === 'button') next = 'trigger'
								await this.sendCmd(control, next)
							}
						}
					}
				} catch (error) {
					this.aiReply = 'AI 调用失败：' + ((error && error.message) || '未知错误')
				} finally {
					this.aiBusy = false
				}
			},
			// 把实时传感器压成很短的一句，跟远程说话一起发给设备 AI。
			// 巴法云单条 128 字节，云函数会按 28 个字符截断，所以这里只取最关键的几项。
			sensorBrief() {
				const map = this.sensorMap || {}
				const value = (key) => {
					const row = map[key]
					if (!row || row.value === undefined || row.value === null || row.value === '') return null
					return row.value
				}
				const parts = []
				const t = value('temperature')
				const h = value('humidity')
				const s = value('smoke')
				const p = value('presence')
				const d = value('distance')
				const w = value('water_level')
				if (t !== null) parts.push('温' + Math.round(Number(t)))
				if (h !== null) parts.push('湿' + Math.round(Number(h)))
				if (s !== null) parts.push('烟' + Math.round(Number(s)))
				if (p !== null) parts.push(p === true || p === 1 || p === '1' ? '有人' : '无人')
				if (d !== null && d > 0) parts.push('距' + Math.round(Number(d)))
				if (w !== null) parts.push('水' + Math.round(Number(w)))
				return parts.slice(0, 6).join('')
			},

			withSensorBrief(text) {
				const brief = this.sensorBrief()
				if (!brief) return text
				return '数据' + brief + '。' + text
			},

			relayIntToCn(n) {
				return ['零', '一', '二', '三', '四'][n] || String(n)
			},
			async playScene(n) {
				const names = { 1: '正常', 2: '空气差', 3: '积水', 4: '火焰', 5: '烟雾' }
				const name = names[n] || ('场景' + n)
				if (this.sceneBusy) return
				this.sceneBusy = true
				this.sceneReply = '发送中：' + name
				try {
					await sendDeviceCommand(this.systemId, 'auto_voice', 's' + n)
					/* 离线也照样下发（设备恢复后会执行），但必须说清楚"可能没执行" */
					this.sceneReply = this.isOnline
						? ('已下发：' + name + '（约 12 秒）')
						: ('已下发：' + name + '，但设备可能离线' + this.offlineDetail() + '，若没反应先检查联网')
					if (this.sceneTimer) clearTimeout(this.sceneTimer)
					this.sceneTimer = setTimeout(() => { this.sceneReply = '' }, 4000)
				} catch (e) {
					this.sceneReply = '失败：' + describeError(e)
				} finally {
					this.sceneBusy = false
				}
			},
			playAllVoices() {
				this.deviceCmd('auto_voice', 'all', '连播全部预录语音')
			},


			onVolumeChanging(e) {
				this.volume = Number(e.detail.value) || 0
			},
			onVolumeChange(e) {
				this.applyVolume(Number(e.detail.value) || 0)
			},
			toggleMute() {
				if (this.volume > 0) {
					this.volumeBeforeMute = this.volume
					this.applyVolume(0)
				} else {
					this.applyVolume(this.volumeBeforeMute || 60)
				}
			},
			async applyVolume(value) {
				if (this.volumeBusy) return
				this.volume = Math.max(0, Math.min(100, Number(value) || 0))
				this.volumeBusy = true
				try {
					await sendDeviceCommand(this.systemId, 'volume', this.volume)
					uni.setStorageSync('wilnis_volume_' + this.systemId, this.volume)
					uni.showToast({ title: '音量 ' + this.volume + '%', icon: 'none', duration: 900 })
				} catch (e) {
					console.error('[detail] set volume failed', e)
					uni.showToast({ title: '音量设置失败', icon: 'none' })
				} finally {
					this.volumeBusy = false
				}
			},
			goObserve() {
				uni.navigateTo({ url: '/pages/observe/observe?id=' + encodeURIComponent(this.systemId) })
			},
			onSwitch(control, event) {
				const value = !!event.detail.value
				const previous = !!this.controlState[control.key]
				this.controlState[control.key] = value
				this.sendCmd(control, value).catch(() => {
					this.controlState[control.key] = previous
				})
			},
			onSliderChanging(control, event) {
				this.controlState[control.key] = Number(event.detail.value) || 0
			},
			onSliderChange(control, event) {
				const value = Number(event.detail.value) || 0
				this.controlState[control.key] = value
				this.sendCmd(control, value).catch(() => {})
			},
			onButton(control) {
				this.sendCmd(control, 'trigger').catch(() => {})
			},
			async sendCmd(control, value) {
				try {
					await sendControl(this.systemId, control.key, { type: control.type, value })
					uni.showToast({ title: (control.label || control.key) + ' 已下发', icon: 'none', duration: 1200 })
					this.refreshLogs()
				} catch (e) {
					console.error('[detail] send control failed', e)
					uni.showToast({ title: '指令发送失败', icon: 'none' })
					throw e
				}
			},
			toggleAccess() {
				this.showAccess = !this.showAccess
			},
			copyAccessKey() {
				if (!this.system.access_key) {
					uni.showToast({ title: '暂无接入密钥', icon: 'none' })
					return
				}
				uni.setClipboardData({
					data: this.system.access_key,
					success: () => uni.showToast({ title: '已复制', icon: 'none' })
				})
			},
			confirmDelete() {
				uni.showModal({
					title: '删除系统',
					content: `确定删除「${this.system.name || '该系统'}」吗？此操作不可恢复。`,
					confirmText: '删除',
					confirmColor: '#f87171',
					success: async (res) => {
						if (!res.confirm) return
						try {
							await deleteSystem(this.systemId)
							this.stopPolling()
							uni.showToast({ title: '已删除', icon: 'none' })
							setTimeout(() => this.goBack(), 500)
						} catch (e) {
							console.error('[detail] delete failed', e)
							uni.showToast({ title: '删除失败', icon: 'none' })
						}
					}
				})
			},
			goBack() {
				uni.navigateBack({
					fail: () => uni.reLaunch({ url: '/pages/index/index' })
				})
			}
		}
	}
</script>

<style lang="scss">
	.page {
		min-height: 100vh;
		background: $wbg;
		padding-bottom: 60rpx;
		box-sizing: border-box;
	}

	.header {
		background: $wbg2;
		border-bottom: 1px solid $wline;
		position: sticky;
		top: 0;
		z-index: 10;
	}
	.header-inner {
		display: flex;
		align-items: center;
		padding: 16rpx 24rpx;
	}
	.back {
		width: 64rpx;
		height: 64rpx;
		display: flex;
		align-items: center;
		justify-content: center;
	}
	.back-arrow {
		font-size: 56rpx;
		color: $wtext;
		line-height: 1;
	}
	.header-title {
		flex: 1;
		text-align: center;
		font-size: 32rpx;
		font-weight: 600;
		color: $wtext;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.header-right {
		width: 64rpx;
		display: flex;
		justify-content: center;
	}
	.status-dot {
		width: 16rpx;
		height: 16rpx;
		border-radius: 50%;
	}
	.status-dot.on {
		background: $waccent2;
		box-shadow: 0 0 12rpx rgba(110, 231, 183, 0.8);
	}
	.status-dot.off {
		background: #4a5568;
	}
	.status-dot.unknown {
		background: #4a5568;
	}

	.content {
		padding: 24rpx 32rpx 0;
	}

	.loading {
		padding-top: 240rpx;
		text-align: center;
		color: $wtext2;
		font-size: 26rpx;
	}

	.error-card {
		margin-top: 24rpx;
		padding: 32rpx;
		border-radius: 16px;
		background: rgba(248, 113, 113, 0.08);
		border: 1px solid rgba(248, 113, 113, 0.3);
	}
	.error-title {
		display: block;
		font-size: 28rpx;
		font-weight: 600;
		color: $wdanger;
	}
	.error-desc {
		display: block;
		font-size: 24rpx;
		color: $wtext2;
		margin-top: 12rpx;
		line-height: 1.6;
		white-space: pre-wrap;
	}
	.error-btn {
		display: inline-block;
		margin-top: 24rpx;
		font-size: 24rpx;
		color: $wtext;
		border: 1px solid $wline;
		border-radius: 30rpx;
		padding: 10rpx 32rpx;
	}

	
.overview {
		padding: 32rpx;
		margin-bottom: 32rpx;
	}
	.ov-top {
		display: flex;
		align-items: center;
	}
	.ov-chip {
		font-size: 20rpx;
		color: $waccent;
		background: rgba(77, 163, 255, 0.12);
		padding: 6rpx 16rpx;
		border-radius: 8rpx;
		margin-right: 16rpx;
		flex-shrink: 0;
	}
	.ov-desc {
		font-size: 24rpx;
		color: $wtext2;
		flex: 1;
	}
	.ov-stats {
		display: flex;
		margin-top: 32rpx;
	}
	.stat {
		flex: 1;
		display: flex;
		flex-direction: column;
		align-items: center;
	}
	.stat + .stat {
		border-left: 1px solid $wline;
	}
	.stat-num {
		font-size: 40rpx;
		font-weight: 700;
		color: $wtext;
	}
	.stat-num.on { color: $waccent2; }
	.stat-num.off { color: $wdanger; }
	.stat-num.unknown { color: $wtext2; }
	.stat-label {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 8rpx;
	}
	.ov-foot {
		display: flex;
		align-items: center;
		justify-content: space-between;
		margin-top: 28rpx;
		padding-top: 24rpx;
		border-top: 1px solid $wline;
	}
	.ov-time {
		font-size: 22rpx;
		color: $wtext2;
	}
	.ov-warn {
		font-size: 22rpx;
		color: $wwarn;
	}

	.section {
		margin-bottom: 40rpx;
	}
	.section-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
		margin-bottom: 20rpx;
	}
	.section-title {
		font-size: 28rpx;
		font-weight: 600;
		color: $wtext;
		margin-bottom: 20rpx;
		display: block;
	}
	.section-title.no-gap {
		margin-bottom: 0;
	}
	.section-toggle {
		font-size: 22rpx;
		color: $waccent;
	}

	.sensor-grid {
		display: flex;
		flex-wrap: wrap;
		justify-content: space-between;
	}
	.sensor {
		width: 48%;
		padding: 28rpx;
		margin-bottom: 20rpx;
		box-sizing: border-box;
	}
	.sensor-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}
	.sensor-label {
		font-size: 24rpx;
		color: $wtext2;
		max-width: 220rpx;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.sensor-body {
		display: flex;
		align-items: flex-end;
		margin-top: 16rpx;
	}
	.live-dot {
		width: 12rpx;
		height: 12rpx;
		border-radius: 50%;
		flex-shrink: 0;
	}
	.live-dot.on {
		background: $waccent2;
		box-shadow: 0 0 8rpx rgba(110, 231, 183, 0.8);
	}
	.live-dot.off {
		background: #4a5568;
	}
	.sensor-value {
		font-size: 52rpx;
		font-weight: 700;
		color: $waccent;
		line-height: 1;
	}
	.sensor-unit {
		font-size: 22rpx;
		color: $wtext2;
		margin-left: 8rpx;
	}

	.control-list {
		display: flex;
		flex-direction: column;
	}
	.control-item {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 28rpx 32rpx;
		margin-bottom: 20rpx;
	}
	.control-info {
		display: flex;
		flex-direction: column;
		min-width: 0;
	}
	.control-label {
		font-size: 28rpx;
		color: $wtext;
		font-weight: 500;
	}
	.control-key {
		font-size: 20rpx;
		color: $wtext2;
		margin-top: 6rpx;
	}
	.control-action {
		display: flex;
		align-items: center;
		flex-shrink: 0;
	}
	.slider-wrap {
		display: flex;
		align-items: center;
	}
	.slider-val {
		font-size: 26rpx;
		color: $waccent;
		font-weight: 600;
		margin-left: 16rpx;
		min-width: 60rpx;
		text-align: right;
	}
	.ctrl-btn {
		background: $waccent;
		color: #0a0e17;
		font-size: 26rpx;
		font-weight: 600;
		padding: 12rpx 36rpx;
		border-radius: 30rpx;
	}

	.nodata {
		padding: 60rpx 0;
		text-align: center;
	}
	.nodata-text {
		font-size: 24rpx;
		color: $wtext2;
	}

	.access {
		padding: 28rpx 32rpx;
	}
	.access-row {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 12rpx 0;
	}
	.access-row.column {
		flex-direction: column;
		align-items: flex-start;
	}
	.access-key {
		font-size: 24rpx;
		color: $wtext2;
		flex-shrink: 0;
		margin-right: 20rpx;
	}
	.access-val {
		font-size: 24rpx;
		color: $wtext;
		word-break: break-all;
	}
	.access-val.small {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 8rpx;
		line-height: 1.5;
	}
	.access-val.mono {
		font-family: Menlo, Consolas, monospace;
	}
	.access-copy {
		align-self: flex-start;
		margin: 8rpx 0 16rpx;
		font-size: 22rpx;
		color: $waccent;
		border: 1px solid rgba(77, 163, 255, 0.4);
		border-radius: 30rpx;
		padding: 8rpx 28rpx;
	}
	.access-hint {
		display: block;
		margin-top: 20rpx;
		font-size: 20rpx;
		color: $wtext2;
		line-height: 1.6;
	}

	.log-list {
		padding: 8rpx 28rpx;
	}
	.log-item {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 20rpx 0;
	}
	.log-item + .log-item {
		border-top: 1px solid $wline;
	}
	.log-main {
		display: flex;
		align-items: center;
		min-width: 0;
	}
	.log-label {
		font-size: 24rpx;
		color: $wtext;
		max-width: 240rpx;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.log-value {
		font-size: 22rpx;
		color: $waccent;
		margin-left: 16rpx;
	}
	.log-time {
		font-size: 20rpx;
		color: $wtext2;
		flex-shrink: 0;
	}

	.dev-panel { padding: 20rpx 24rpx; }
	.dev-hint { font-size: 22rpx; color: $wtext2; line-height: 1.7; padding: 6rpx 0 2rpx; }
	.dev-row { display: flex; align-items: center; justify-content: space-between; padding: 10rpx 0; border-bottom: 1px solid $wline; }
	.dev-row:last-of-type { border-bottom: 0; }
	.dev-label { font-size: 24rpx; color: $wtext; }
	.dev-actions { display: flex; gap: 10rpx; flex-wrap: wrap; justify-content: flex-end; }
	.dev-btn { min-width: 74rpx; padding: 8rpx 18rpx; border-radius: 10rpx; text-align: center; font-size: 22rpx; border: 1px solid $wline; color: $wtext2; }
	.dev-btn.on { color: $waccent2; border-color: rgba(110,231,183,.45); background: rgba(110,231,183,.10); }
	.dev-btn.off { color: $wdanger; border-color: rgba(248,113,113,.45); background: rgba(248,113,113,.10); }
	.dev-btn.mini { font-size: 21rpx; padding: 7rpx 14rpx; }
	.dev-text-row { display: flex; gap: 12rpx; padding: 14rpx 0; border-bottom: 1px solid $wline; }
	.dev-input { flex: 1; min-height: 64rpx; background: rgba(255,255,255,.04); border: 1px solid $wline; border-radius: 10rpx; padding: 0 16rpx; font-size: 23rpx; color: $wtext; }
	.dev-send { padding: 0 22rpx; display: flex; align-items: center; border-radius: 10rpx; background: $waccent; color: #0a0e17; font-size: 23rpx; }

	.forecast {
		padding: 24rpx 28rpx;
		border-left: 6rpx solid $waccent;
	}

	.forecast-lv1 {
		border-left-color: $wdanger;
		background: rgba(248, 113, 113, 0.08);
	}

	.forecast-lv2 {
		border-left-color: $wwarn;
		background: rgba(251, 191, 36, 0.08);
	}

	.forecast-lv3 {
		border-left-color: $waccent2;
		background: rgba(110, 231, 183, 0.07);
	}

	.forecast-head {
		display: flex;
		align-items: center;
		gap: 14rpx;
		margin-bottom: 12rpx;
	}

	.forecast-level {
		font-size: 22rpx;
		font-weight: 600;
		padding: 5rpx 14rpx;
		border-radius: 8rpx;
		background: rgba(77, 163, 255, 0.16);
		color: $waccent;
		flex-shrink: 0;
	}

	.forecast-lv1 .forecast-level {
		background: rgba(248, 113, 113, 0.18);
		color: $wdanger;
	}

	.forecast-lv2 .forecast-level {
		background: rgba(251, 191, 36, 0.18);
		color: $wwarn;
	}

	.forecast-lv3 .forecast-level {
		background: rgba(110, 231, 183, 0.15);
		color: $waccent2;
	}

	.forecast-title {
		font-size: 26rpx;
		font-weight: 600;
		color: $wtext;
	}

	.forecast-text {
		display: block;
		font-size: 23rpx;
		line-height: 1.7;
		color: $wtext;
	}

	.forecast-basis {
		display: block;
		font-size: 21rpx;
		color: $wtext2;
		margin-top: 10rpx;
	}

	.alert-banner {
		display: flex;
		align-items: center;
		padding: 24rpx 28rpx;
		margin-bottom: 24rpx;
		border-radius: 16px;
		background: rgba(248, 113, 113, 0.12);
		border: 1px solid rgba(248, 113, 113, 0.35);
	}
	.alert-banner-ico {
		font-size: 40rpx;
		margin-right: 20rpx;
	}
	.alert-banner-text {
		display: flex;
		flex-direction: column;
	}
	.alert-banner-title {
		font-size: 28rpx;
		font-weight: 600;
		color: $wdanger;
	}
	.alert-banner-desc {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 4rpx;
	}

	.care {
		padding: 28rpx 32rpx;
		margin-bottom: 32rpx;
	}
	.care-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}
	.care-title {
		font-size: 28rpx;
		font-weight: 600;
		color: $wtext;
	}
	.care-time {
		font-size: 20rpx;
		color: $wtext2;
	}
	.care-grid {
		display: flex;
		margin-top: 24rpx;
	}
	.care-item {
		flex: 1;
		display: flex;
		flex-direction: column;
	}
	.care-label {
		font-size: 22rpx;
		color: $wtext2;
	}
	.care-value {
		font-size: 40rpx;
		font-weight: 700;
		color: $wtext;
		margin-top: 8rpx;
	}
	.care-value.danger {
		color: $wdanger;
	}
	.care-value.warn {
		color: $wwarn;
	}

	.alert-list {
		padding: 8rpx 28rpx;
	}
	.alert-item {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 20rpx 0;
	}
	.alert-item + .alert-item {
		border-top: 1px solid $wline;
	}
	.alert-main {
		display: flex;
		flex-direction: column;
		min-width: 0;
		flex: 1;
	}
	.alert-line {
		display: flex;
		align-items: center;
	}
	.alert-level {
		font-size: 20rpx;
		padding: 2rpx 10rpx;
		border-radius: 6rpx;
		margin-right: 12rpx;
		flex-shrink: 0;
	}
	.alert-level.critical {
		background: rgba(248, 113, 113, 0.18);
		color: $wdanger;
	}
	.alert-level.warn {
		background: rgba(251, 191, 36, 0.18);
		color: $wwarn;
	}
	.alert-level.info {
		background: rgba(77, 163, 255, 0.18);
		color: $waccent;
	}
	.alert-msg {
		font-size: 24rpx;
		color: $wtext;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.alert-time {
		font-size: 20rpx;
		color: $wtext2;
		margin-top: 6rpx;
	}
	.alert-ack {
		font-size: 22rpx;
		color: #0a0e17;
		background: $waccent;
		padding: 8rpx 24rpx;
		border-radius: 30rpx;
		flex-shrink: 0;
		margin-left: 16rpx;
	}
	.alert-acked {
		font-size: 20rpx;
		color: $wtext2;
		flex-shrink: 0;
		margin-left: 16rpx;
	}

	.source {
		padding: 28rpx 32rpx;
	}
	.source-row {
		display: flex;
		align-items: center;
	}
	.source-label {
		font-size: 24rpx;
		color: $wtext2;
		width: 160rpx;
		flex-shrink: 0;
	}
	.source-input {
		flex: 1;
		height: 64rpx;
		background: $wbg3;
		border-radius: 10rpx;
		padding: 0 20rpx;
		font-size: 26rpx;
		color: $wtext;
	}
	.type-tabs {
		display: flex;
		flex: 1;
	}
	.type-tab {
		font-size: 24rpx;
		color: $wtext2;
		border: 1px solid $wline;
		border-radius: 10rpx;
		padding: 8rpx 28rpx;
		margin-right: 16rpx;
	}
	.type-tab.active {
		color: #0a0e17;
		background: $waccent;
		border-color: $waccent;
		font-weight: 600;
	}
	.source-actions {
		display: flex;
		margin-top: 20rpx;
	}
	.source-btn {
		flex: 1;
		text-align: center;
		font-size: 24rpx;
		color: $wtext;
		border: 1px solid $wline;
		border-radius: 30rpx;
		padding: 12rpx 0;
	}
	.source-btn + .source-btn {
		margin-left: 20rpx;
	}
	.source-btn.primary {
		background: $waccent;
		color: #0a0e17;
		border-color: $waccent;
		font-weight: 600;
	}
	.source-hint {
		display: block;
		margin-top: 16rpx;
		font-size: 20rpx;
		color: $wtext2;
		line-height: 1.6;
	}

	.share-code-row {
		display: flex;
		align-items: center;
		justify-content: space-between;
		margin-bottom: 16rpx;
	}
	.share-code {
		font-family: 'SF Mono', Menlo, monospace;
		font-size: 44rpx;
		font-weight: 700;
		letter-spacing: 8rpx;
		color: #38bdf8;
	}
	.danger-zone {
		margin-top: 20rpx;
	}	.delete-btn {
		text-align: center;
		color: $wdanger;
		font-size: 26rpx;
		padding: 24rpx 0;
		border: 1px solid rgba(248, 113, 113, 0.3);
		border-radius: 16rpx;
	}

	.list-bottom {
		height: 40rpx;
	}

	.ai-mask {
		position: fixed;
		top: 0;
		right: 0;
		bottom: 0;
		left: 0;
		z-index: 999;
		background: rgba(8, 14, 24, 0.55);
		display: flex;
		align-items: center;
		justify-content: center;
		padding: 40rpx;
	}

	.ai-card {
		width: 100%;
		max-width: 620rpx;
		background: #fff;
		border-radius: 24rpx;
		padding: 32rpx 28rpx;
		display: flex;
		flex-direction: column;
	}

	.ai-badge {
		align-self: flex-start;
		font-size: 22rpx;
		color: #4da3ff;
		background: rgba(77, 163, 255, 0.12);
		padding: 6rpx 16rpx;
		border-radius: 999rpx;
		margin-bottom: 16rpx;
	}

	.ai-text {
		font-size: 30rpx;
		line-height: 1.5;
		color: #1f2b3d;
	}

	.ai-count {
		margin-top: 14rpx;
		font-size: 22rpx;
		color: #8a94a6;
	}

	.ai-actions {
		display: flex;
		gap: 20rpx;
		margin-top: 28rpx;
	}

	.ai-btn {
		flex: 1;
		height: 76rpx;
		border-radius: 16rpx;
		display: flex;
		align-items: center;
		justify-content: center;
		font-size: 28rpx;
	}

	.ai-btn.ghost {
		background: #f2f4f8;
		color: #4a5568;
	}

	.ai-btn.primary {
		background: #4da3ff;
		color: #fff;
	}

	.ai-panel {
		padding: 26rpx 24rpx;
		display: flex;
		flex-direction: column;
		gap: 18rpx;
		background: linear-gradient(180deg, #151c27 0%, #10161f 100%);
		border: 1rpx solid rgba(255, 255, 255, 0.06);
		border-radius: 24rpx;
		box-shadow: 0 18rpx 46rpx rgba(0, 0, 0, 0.28);
	}

	.ai-compose {
		position: relative;
		display: flex;
		flex-direction: column;
	}

	.ai-input {
		width: 100%;
		min-height: 116rpx;
		background: rgba(255, 255, 255, 0.035);
		border: 1rpx solid rgba(255, 255, 255, 0.08);
		border-radius: 18rpx;
		padding: 20rpx 22rpx 38rpx;
		font-size: 28rpx;
		line-height: 1.6;
		color: #e8f1ff;
		box-sizing: border-box;
		transition: border-color 0.18s ease, background 0.18s ease, box-shadow 0.18s ease;
	}

	.ai-input.focused {
		background: rgba(77, 163, 255, 0.06);
		border-color: rgba(77, 163, 255, 0.7);
		box-shadow: 0 0 0 5rpx rgba(77, 163, 255, 0.12);
	}

	.ai-meta {
		display: flex;
		justify-content: flex-end;
		margin-top: -28rpx;
		padding: 0 18rpx 8rpx 0;
		position: relative;
		z-index: 2;
		pointer-events: none;
	}

	.ai-count {
		font-size: 20rpx;
		color: #64748b;
		letter-spacing: 0.5rpx;
	}

	.ai-send {
		align-self: flex-end;
		padding: 15rpx 42rpx;
		background: linear-gradient(135deg, #58b0ff 0%, #2f7ce0 100%);
		color: #fff;
		border-radius: 18rpx;
		font-size: 28rpx;
		font-weight: 500;
		letter-spacing: 1rpx;
		box-shadow: 0 10rpx 24rpx rgba(47, 124, 224, 0.3);
	}

	.ai-send.disabled {
		opacity: 0.45;
		box-shadow: none;
	}

	.demo-hint {
		font-size: 25rpx;
		line-height: 1.6;
		color: #8fa2bb;
	}

	.demo-send {
		align-self: stretch;
		text-align: center;
	}

	.demo-row {
		display: flex;
		justify-content: flex-end;
	}

	.more-toggle {
		text-align: center;
		font-size: 24rpx;
		color: $wtext2;
		padding: 20rpx 0;
	}
	.scene-btn {
		flex: 1;
		text-align: center;
		font-size: 24rpx;
		color: #cfe4ff;
		padding: 14rpx 0;
		border: 1px solid rgba(77, 163, 255, 0.35);
		border-radius: 12rpx;
		background: rgba(77, 163, 255, 0.10);
	}
	.demo-btn {
		font-size: 24rpx;
		color: #8fa2bb;
		padding: 8rpx 10rpx;
	}

	.observe-entry {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 24rpx 28rpx;
	}

	.observe-entry-left {
		display: flex;
		align-items: center;
		gap: 20rpx;
	}

	.observe-entry-ico {
		font-size: 42rpx;
	}

	.observe-entry-text {
		display: flex;
		flex-direction: column;
	}

	.observe-entry-title {
		font-size: 28rpx;
		color: $wtext;
		font-weight: 600;
	}

	.observe-entry-desc {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 4rpx;
	}

	.observe-entry-arrow {
		font-size: 24rpx;
		color: $waccent;
	}

	.volume-card {
		padding: 28rpx 30rpx 20rpx;
	}

	.volume-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}

	.volume-left {
		display: flex;
		align-items: center;
		gap: 18rpx;
	}

	.volume-icon {
		font-size: 44rpx;
		line-height: 1;
	}

	.volume-text {
		display: flex;
		flex-direction: column;
	}

	.volume-label {
		font-size: 30rpx;
		font-weight: 600;
		color: #eef5ff;
	}

	.volume-sub {
		font-size: 22rpx;
		color: #8fa2bb;
		margin-top: 4rpx;
	}

	.volume-value {
		font-size: 36rpx;
		font-weight: 700;
		color: #4da3ff;
	}

	.volume-slider {
		margin: 22rpx 0 6rpx;
	}

	.volume-actions {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}

	.volume-btn {
		font-size: 24rpx;
		color: #cfe2ff;
		background: rgba(77, 163, 255, 0.14);
		border-radius: 999rpx;
		padding: 10rpx 22rpx;
	}

	.volume-hint {
		font-size: 22rpx;
		color: #7e8ea6;
	}

	.ai-reply {
		font-size: 26rpx;
		line-height: 1.7;
		color: #cfe2ff;
		background: rgba(77, 163, 255, 0.09);
		border-left: 4rpx solid #4da3ff;
		border-radius: 12rpx;
		padding: 16rpx 20rpx;
	}

	.input-placeholder {
		color: #66768e;
	}

	.trend-card {
		padding: 24rpx 20rpx 16rpx;
	}

	.trend-canvas {
		width: 100%;
		height: 180px;
	}

	.trend-legend {
		display: flex;
		justify-content: center;
		gap: 40rpx;
		margin-top: 8rpx;
		font-size: 22rpx;
	}

	.legend-air {
		color: #4da3ff;
	}

	.legend-water {
		color: #22c55e;
	}

</style>
