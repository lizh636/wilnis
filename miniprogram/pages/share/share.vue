<template>
	<view class="page">
		<view class="header" :style="{ paddingTop: statusBarHeight + 'px' }">
			<view class="header-inner" :style="{ paddingRight: capsuleInset + 'px' }">
				<view class="back" hover-class="is-hover" @tap="goBack">
					<text class="back-arrow">‹</text>
				</view>
				<text class="header-title">共享系统</text>
				<view class="header-right"></view>
			</view>
		</view>

		<view class="content">
			<view v-if="!system" class="intro w-card">
				<text class="intro-title">输入分享码</text>
				<text class="intro-desc">让系统主人在详情页生成 6 位分享码，输入后即可查看他的设备数据{{ canControlHint }}。</text>
				<input class="code-input" v-model="code" maxlength="6" placeholder="例如 AB3K9Z" placeholder-class="input-placeholder" />
				<view class="primary-btn" hover-class="is-hover" @tap="load">{{ loading ? '查询中…' : '查看共享系统' }}</view>
				<text v-if="error" class="error-text">{{ error }}</text>
			</view>

			<block v-else>
				<view class="system-card w-card">
					<view class="sys-head">
						<text class="sys-name">{{ system.name }}</text>
						<text class="sys-tag">{{ system.share_mode === 'control' ? '可控制' : '只读' }}</text>
					</view>
					<text class="sys-desc">{{ system.description || '共享设备' }}</text>
				</view>

				<view v-if="sensorRows.length" class="section">
					<text class="section-title">传感器</text>
					<view class="sensor-grid">
						<view v-for="item in sensorRows" :key="item.key" class="sensor w-card">
							<text class="sensor-label">{{ item.label }}</text>
							<view class="sensor-body">
								<text class="sensor-value">{{ item.text }}</text>
								<text v-if="item.unit" class="sensor-unit">{{ item.unit }}</text>
							</view>
						</view>
					</view>
				</view>

				<view v-if="alerts.length" class="section">
					<text class="section-title">警告记录</text>
					<view class="alert-list w-card">
						<view v-for="(item, index) in alerts" :key="index" class="alert-item">
							<view class="alert-line">
								<text class="alert-level">{{ levelText(item.level) }}</text>
								<text class="alert-msg">{{ item.message }}</text>
							</view>
							<text class="alert-time">{{ timeText(item.created_at) }}</text>
						</view>
					</view>
				</view>

				<view v-if="canControl" class="section">
					<text class="section-title">远程控制</text>
					<view class="control w-card">
						<text class="control-hint">点击后设备的声光模块响 5 秒，并计入报警次数。</text>
						<view class="alarm-btn" hover-class="is-hover" @tap="triggerAlarm">
							{{ triggering ? '发送中…' : '声光报警' }}
						</view>
					</view>
				</view>

				<view class="switch-code" hover-class="is-hover" @tap="reset">
					<text>换一个分享码</text>
				</view>
			</block>
		</view>
	</view>
</template>

<script>
	import { getShared, controlShared } from '../../utils/api.js'
	import { formatSensorValue, formatRelativeTime, getStatusBarHeight, getCapsuleInset } from '../../utils/format.js'

	export default {
		data() {
			return {
				statusBarHeight: 20,
				capsuleInset: 12,
				code: '',
				loading: false,
				error: '',
				system: null,
				sensorMap: {},
				alerts: [],
				triggering: false
			}
		},
		computed: {
			canControl() {
				return !!(this.system && this.system.share_mode === 'control' && (this.system.controls || []).some((item) => item && item.key === 'alarm'))
			},
			canControlHint() {
				return this.system && this.system.share_mode === 'control' ? '并控制报警' : ''
			},
			sensorRows() {
				if (!this.system) return []
				return (this.system.sensors || []).map((sensor) => ({
					key: sensor.key,
					label: sensor.label || sensor.key,
					unit: sensor.unit || '',
					text: formatSensorValue(this.sensorMap[sensor.key], sensor)
				}))
			}
		},
		onLoad(query) {
			this.statusBarHeight = getStatusBarHeight()
			this.capsuleInset = getCapsuleInset()
			if (query && query.code) {
				this.code = String(query.code).toUpperCase()
				this.load()
			}
		},
		methods: {
			goBack() {
				uni.navigateBack()
			},
			async load() {
				if (this.loading) return
				const code = String(this.code || '').trim().toUpperCase()
				if (code.length !== 6) {
					this.error = '分享码是 6 位字母数字'
					return
				}
				this.loading = true
				this.error = ''
				try {
					const result = await getShared(code)
					this.system = result.system
					this.alerts = Array.isArray(result.alerts) ? result.alerts : []
					const map = {}
					;(result.sensors || []).forEach((row) => {
						if (row && row.key) map[row.key] = row
					})
					this.sensorMap = map
					this.code = code
				} catch (error) {
					this.error = describeError(error)
				} finally {
					this.loading = false
				}
			},
			async triggerAlarm() {
				if (this.triggering) return
				this.triggering = true
				try {
					await controlShared(this.code, 'alarm', { value: 'trigger' })
					uni.showToast({ title: '已发送，设备响 5 秒', icon: 'none' })
					setTimeout(() => this.load(), 2600)
				} catch (error) {
					uni.showModal({ title: '发送失败', content: describeError(error), showCancel: false })
				} finally {
					this.triggering = false
				}
			},
			reset() {
				this.system = null
				this.alerts = []
				this.sensorMap = {}
				this.error = ''
				this.code = ''
			},
			levelText(level) {
				if (level === 'critical') return 'Ⅰ级'
				if (level === 'warn') return 'Ⅱ级'
				return 'Ⅲ级'
			},
			timeText(value) {
				return formatRelativeTime(value)
			},
			describeError
		}
	}

	function describeError(error) {
		if (!error) return '操作失败'
		return error.message || error.errMsg || '操作失败'
	}
</script>

<style lang="scss" scoped>
	.page {
		min-height: 100vh;
		background: #0a0e17;
		color: #e5e7eb;
	}
	.header {
		background: rgba(10, 14, 23, 0.92);
		border-bottom: 1px solid rgba(148, 163, 184, 0.12);
	}
	.header-inner {
		height: 44px;
		display: flex;
		align-items: center;
		padding-left: 12px;
	}
	.back {
		width: 36px;
		height: 36px;
		display: flex;
		align-items: center;
		justify-content: center;
	}
	.back-arrow {
		font-size: 30px;
		color: #e5e7eb;
		line-height: 1;
	}
	.header-title {
		flex: 1;
		text-align: center;
		font-size: 16px;
		font-weight: 600;
	}
	.header-right {
		width: 36px;
	}
	.content {
		padding: 20px 16px 40px;
	}
	.w-card {
		background: #111827;
		border: 1px solid rgba(148, 163, 184, 0.14);
		border-radius: 16px;
	}
	.intro {
		padding: 24px 20px;
	}
	.intro-title {
		display: block;
		font-size: 20px;
		font-weight: 600;
		margin-bottom: 8px;
	}
	.intro-desc {
		display: block;
		font-size: 12px;
		color: #94a3b8;
		line-height: 1.6;
		margin-bottom: 18px;
	}
	.code-input {
		height: 48px;
		background: #0f172a;
		border: 1px solid rgba(148, 163, 184, 0.2);
		border-radius: 10px;
		padding: 0 14px;
		font-size: 20px;
		letter-spacing: 6px;
		text-align: center;
		color: #e5e7eb;
		margin-bottom: 14px;
	}
	.primary-btn {
		height: 44px;
		line-height: 44px;
		text-align: center;
		background: #38bdf8;
		color: #0a0e17;
		font-weight: 600;
		border-radius: 22px;
	}
	.error-text {
		display: block;
		margin-top: 12px;
		font-size: 12px;
		color: #f87171;
		text-align: center;
	}
	.system-card {
		padding: 18px 20px;
		margin-bottom: 18px;
	}
	.sys-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}
	.sys-name {
		font-size: 19px;
		font-weight: 600;
	}
	.sys-tag {
		font-size: 11px;
		color: #38bdf8;
		border: 1px solid rgba(56, 189, 248, 0.4);
		border-radius: 10px;
		padding: 2px 8px;
	}
	.sys-desc {
		display: block;
		margin-top: 8px;
		font-size: 12px;
		color: #94a3b8;
	}
	.section {
		margin-bottom: 18px;
	}
	.section-title {
		display: block;
		font-size: 13px;
		color: #94a3b8;
		margin-bottom: 10px;
	}
	.sensor-grid {
		display: flex;
		flex-wrap: wrap;
		gap: 10px;
	}
	.sensor {
		width: calc(50% - 5px);
		box-sizing: border-box;
		padding: 14px;
	}
	.sensor-label {
		font-size: 12px;
		color: #94a3b8;
	}
	.sensor-body {
		display: flex;
		align-items: baseline;
		margin-top: 6px;
	}
	.sensor-value {
		font-size: 24px;
		font-weight: 600;
	}
	.sensor-unit {
		font-size: 12px;
		color: #64748b;
		margin-left: 4px;
	}
	.alert-list {
		padding: 4px 16px;
	}
	.alert-item {
		padding: 12px 0;
		border-bottom: 1px solid rgba(148, 163, 184, 0.1);
	}
	.alert-item:last-child {
		border-bottom: none;
	}
	.alert-line {
		display: flex;
		align-items: center;
	}
	.alert-level {
		font-size: 10px;
		color: #fbbf24;
		border: 1px solid rgba(251, 191, 36, 0.4);
		border-radius: 8px;
		padding: 1px 6px;
		margin-right: 8px;
	}
	.alert-msg {
		flex: 1;
		font-size: 13px;
	}
	.alert-time {
		display: block;
		margin-top: 6px;
		font-size: 11px;
		color: #64748b;
	}
	.control {
		padding: 16px;
	}
	.control-hint {
		display: block;
		font-size: 12px;
		color: #94a3b8;
		margin-bottom: 12px;
	}
	.alarm-btn {
		height: 46px;
		line-height: 46px;
		text-align: center;
		background: rgba(248, 113, 113, 0.16);
		border: 1px solid rgba(248, 113, 113, 0.5);
		color: #f87171;
		font-weight: 600;
		border-radius: 23px;
	}
	.switch-code {
		margin-top: 8px;
		text-align: center;
		font-size: 12px;
		color: #64748b;
		padding: 12px;
	}
	.input-placeholder {
		color: #475569;
	}
</style>
