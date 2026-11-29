<template>
	<view class="page">
		<view class="header" :style="{ paddingTop: statusBarHeight + 'px' }">
			<view class="header-inner" :style="{ paddingRight: capsuleInset + 'px' }">
				<view class="back" hover-class="is-hover" @tap="goBack"><text class="back-arrow">‹</text></view>
				<text class="header-title">云台控制</text>
				<text class="header-ver">v1.0.38</text>
				<view class="header-right"><view class="status-dot" :class="moving ? 'on' : 'off'"></view></view>
			</view>
		</view>

		<view class="content">
			<view class="section">
				<view class="pad-card w-card">
					<view class="pad-head">
						<text class="pad-hint">长按方向键持续转动，松手立刻停</text>
						<view class="pad-live"><view class="pad-dot" :class="{ on: !moving }"></view><text>{{ moving ? '转动中' : '就绪' }}</text></view>
					</view>
					<view class="pad-test" hover-class="is-hover" @tap="testMotor">测试电机</view>
					<view class="pad">
						<view class="pad-btn up" hover-class="is-hover" @touchstart.stop="startMove('up')" @touchend.stop="stopMove('up')" @touchcancel.stop="stopMove('up')" @tap="tapMove('up')">▲</view>
						<view class="pad-mid">
							<view class="pad-btn left" hover-class="is-hover" @touchstart.stop="startMove('left')" @touchend.stop="stopMove('left')" @touchcancel.stop="stopMove('left')" @tap="tapMove('left')">◀</view>
							<view class="pad-btn center" hover-class="is-hover" @tap="centerGimbal">◎</view>
							<view class="pad-btn right" hover-class="is-hover" @touchstart.stop="startMove('right')" @touchend.stop="stopMove('right')" @touchcancel.stop="stopMove('right')" @tap="tapMove('right')">▶</view>
						</view>
						<view class="pad-btn down" hover-class="is-hover" @touchstart.stop="startMove('down')" @touchend.stop="stopMove('down')" @touchcancel.stop="stopMove('down')" @tap="tapMove('down')">▼</view>
					</view>
					<view class="preset-row">
						<view class="preset-btn" hover-class="is-hover" @tap="saveView">记住当前视角</view>
						<view class="preset-btn primary" hover-class="is-hover" @tap="backView">回到记住视角</view>
					</view>
					<text v-if="padReply" class="ai-reply">{{ padReply }}</text>
				</view>
				<text v-if="errorText" class="error-line">{{ errorText }}</text>
			</view>

			<view class="section">
				<view class="observe-tip w-card">
					<text class="tip-title">画面在哪看</text>
					<text class="tip-text">本页只负责调整摄像头朝向。实时画面在相机厂商的手机 App 里看，告警由本小程序推送；两边各自独立，互不影响。</text>
				</view>
			</view>
		</view>
	</view>
</template>

<script>
	import { sendDeviceCommand } from '../../utils/api.js'
	import { getStatusBarHeight, getCapsuleInset, describeError } from '../../utils/format.js'

	export default {
		data() {
			return {
				statusBarHeight: getStatusBarHeight(),
				capsuleInset: getCapsuleInset(),
				systemId: '',
				moving: false,
				jogTimers: [null, null],
				jogDirs: ['', ''],
				suppressTap: false,
				padReply: '',
				errorText: ''
			}
		},
		onLoad(query) {
			this.systemId = query && query.id ? decodeURIComponent(query.id) : ''
			if (!this.systemId) this.errorText = '缺少系统 ID'
		},
		onHide() { this.stopAll() },
		onUnload() { this.stopAll() },
		methods: {
			axisOf(direction) {
				return (direction === 'up' || direction === 'down') ? 1 : 0
			},
			// 长按：每轴 800ms 发一次同方向心跳，固件 1.2s 收不到自动停
			startMove(direction) {
				const axis = this.axisOf(direction)
				if (this.jogDirs[axis] === direction) return
				if (this.jogDirs[axis]) this.stopAxis(axis)
				this.jogDirs[axis] = direction
				this.moving = true
				this.padReply = '云台转动中，松手停止…'
				this.sendJog(direction)
				if (this.jogTimers[axis]) clearInterval(this.jogTimers[axis])
				this.jogTimers[axis] = setInterval(() => this.sendJog(direction), 800)
			},
			async sendJog(direction) {
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', direction)
				} catch (e) {
					this.padReply = '发送失败：' + describeError(e)
					this.stopAxis(this.axisOf(direction))
				}
			},
			// 兼容 tap：短按走一小段，不依赖 touchstart
			async tapMove(direction) {
				if (this.suppressTap) return
				const axis = this.axisOf(direction)
				if (this.jogDirs[axis]) return
				this.moving = true
				this.padReply = '点击：' + direction + '，转动中…'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', direction)
					setTimeout(async () => {
						try { await sendDeviceCommand(this.systemId, 'gimbal', axis === 0 ? 'stopYaw' : 'stopPitch') } catch (e) {}
						this.moving = false
						this.padReply = '点击转动完成'
					}, 500)
				} catch (e) {
					this.moving = false
					this.padReply = '发送失败：' + describeError(e)
				}
			},
			async stopAxis(axis) {
				if (this.jogTimers[axis]) {
					clearInterval(this.jogTimers[axis])
					this.jogTimers[axis] = null
				}
				if (!this.jogDirs[axis]) return
				this.jogDirs[axis] = ''
				const cmd = axis === 0 ? 'stopYaw' : 'stopPitch'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', cmd)
				} catch (e) {
					console.warn('[observe] stop axis failed', e)
				}
				this.suppressTap = true
				setTimeout(() => { this.suppressTap = false }, 350)
				if (!this.jogDirs[0] && !this.jogDirs[1]) {
					this.moving = false
					this.padReply = '已松手，云台停止'
				}
			},
			async stopMove(direction) {
				await this.stopAxis(this.axisOf(direction))
			},
			async stopAll() {
				await this.stopAxis(0)
				await this.stopAxis(1)
			},
			async testMotor() {
				this.padReply = '测试：向右转…'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', 'right')
					setTimeout(() => {
						sendDeviceCommand(this.systemId, 'gimbal', 'stopYaw').catch(() => {})
						this.padReply = '测试指令已发送'
					}, 700)
				} catch (e) {
					this.padReply = '测试失败：' + describeError(e)
				}
			},
			async centerGimbal() {
				await this.stopAll()
				this.padReply = '云台回中…'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', 'center')
					this.padReply = '云台回中完成'
				} catch (e) {
					this.padReply = '回中失败：' + describeError(e)
				}
			},
			async saveView() {
				this.padReply = '正在记住当前视角…'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', 'save')
					this.padReply = '已记住当前视角'
				} catch (e) {
					this.padReply = '记住失败：' + describeError(e)
				}
			},
			async backView() {
				await this.stopAll()
				this.padReply = '回到记住的视角…'
				try {
					await sendDeviceCommand(this.systemId, 'gimbal', 'back')
					this.padReply = '已回到记住的视角'
				} catch (e) {
					this.padReply = '回位失败：' + describeError(e)
				}
			},
			goBack() { uni.navigateBack() }
		}
	}
</script>

<style lang="scss">
	.page { min-height: 100vh; background: $wbg; padding-bottom: 60rpx; box-sizing: border-box; }
	.header { background: $wbg2; border-bottom: 1px solid $wline; position: sticky; top: 0; z-index: 10; }
	.header-inner { display: flex; align-items: center; height: 88rpx; padding-left: 24rpx; }
	.back { width: 64rpx; height: 64rpx; display: flex; align-items: center; justify-content: center; }
	.back-arrow { font-size: 56rpx; color: $wtext; line-height: 1; }
	.header-title { flex: 1; font-size: 32rpx; font-weight: 600; color: $wtext; }
	.header-ver { font-size: 20rpx; color: $wtext2; margin-right: 16rpx; }
	.header-right { width: 48rpx; display: flex; justify-content: flex-end; padding-right: 24rpx; }
	.status-dot { width: 14rpx; height: 14rpx; border-radius: 50%; background: $wtext2; }
	.status-dot.on { background: $waccent2; box-shadow: 0 0 12rpx rgba(110, 231, 183, 0.8); }
	.status-dot.off { background: $wdanger; }
	.content { padding: 24rpx; }
	.section { margin-bottom: 30rpx; }
	.error-line { display: block; margin-top: 10rpx; font-size: 22rpx; color: $wdanger; }
	.pad-card { padding: 28rpx; }
	.pad-test { align-self: flex-end; font-size: 20rpx; color: $wtext2; padding: 6rpx 14rpx; border: 1px solid $wline; border-radius: 8rpx; margin-bottom: 12rpx; }
	.pad-head { display: flex; align-items: center; justify-content: space-between; margin-bottom: 20rpx; gap: 12rpx; }
	.pad-hint { display: block; font-size: 22rpx; color: $wtext2; }
	.pad-live { display: flex; align-items: center; gap: 8rpx; flex-shrink: 0; font-size: 21rpx; color: $wtext2; }
	.pad-dot { width: 12rpx; height: 12rpx; border-radius: 50%; background: $wwarn; }
	.pad-dot.on { background: $waccent2; box-shadow: 0 0 8rpx rgba(110,231,183,.75); }
	.pad { display: flex; flex-direction: column; align-items: center; }
	.pad-mid { display: flex; align-items: center; gap: 28rpx; margin: 16rpx 0; }
	.pad-btn { width: 112rpx; height: 112rpx; border-radius: 28rpx; background: rgba(77, 163, 255, 0.14); border: 1px solid rgba(77, 163, 255, 0.35); color: $waccent; font-size: 42rpx; display: flex; align-items: center; justify-content: center; }
	.pad-btn.center { background: rgba(110, 231, 183, 0.12); color: $waccent2; border-color: rgba(110, 231, 183, 0.35); }
	.preset-row { display: flex; gap: 16rpx; margin-top: 24rpx; }
	.preset-btn { flex: 1; text-align: center; font-size: 24rpx; color: $wtext; padding: 18rpx 0; border: 1px solid $wline; border-radius: 14rpx; }
	.preset-btn.primary { color: $waccent; border-color: rgba(77, 163, 255, 0.45); background: rgba(77, 163, 255, 0.12); }
	.observe-tip { padding: 26rpx; }
	.tip-title { display: block; font-size: 24rpx; color: $wtext; font-weight: 600; margin-bottom: 10rpx; }
	.tip-text { font-size: 22rpx; color: $wtext2; line-height: 1.7; }
	.ai-reply { display: block; margin-top: 18rpx; font-size: 24rpx; color: $wtext2; }
</style>
