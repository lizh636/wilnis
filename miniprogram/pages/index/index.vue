<template>
	<view class="page">
		<!-- 顶部：状态栏占位 + 标题 + 概览 -->
		<view class="header" :style="{ paddingTop: statusBarHeight + 'px' }">
			<view class="header-inner" :style="{ paddingRight: capsuleInset + 'px' }">
				<view class="brand">
					<view class="brand-logo">威</view>
					<view class="brand-text">
						<text class="brand-title">威尔尼斯</text>
						<text class="brand-sub">单片机系统监控中心</text>
					</view>
				</view>
				<view class="header-add" hover-class="is-hover" @tap="goAdd">
					<text class="add-icon">＋</text>
				</view>
			</view>

			<view class="summary" v-if="cards.length">
				<view class="summary-item">
					<text class="summary-num">{{ cards.length }}</text>
					<text class="summary-label">系统</text>
				</view>
				<view class="summary-item">
					<text class="summary-num green">{{ onlineCount }}</text>
					<text class="summary-label">在线</text>
				</view>
				<view class="summary-item">
					<text class="summary-num">{{ sensorTotal }}</text>
					<text class="summary-label">传感器</text>
				</view>
				<view class="summary-item">
					<text class="summary-num">{{ controlTotal }}</text>
					<text class="summary-label">控制项</text>
				</view>
			</view>
		</view>

		<view class="content">
			<!-- 未处理告警：放在最上面，一眼能看到 -->
			<view v-if="alertCount > 0 && !unsupported" class="alert-banner" hover-class="is-hover" @tap="openFirstAlert">
				<text class="alert-banner-ico">⚠️</text>
				<view class="alert-banner-text">
					<text class="alert-banner-title">{{ alertCount }} 个系统有未处理警告</text>
					<text class="alert-banner-desc">点击进入详情查看并确认</text>
				</view>
			</view>

			<view class="share-link" hover-class="is-hover" @tap="goShare">
				<text>有分享码？查看共享系统 →</text>
			</view>

			<!-- 浏览器预览：没有微信身份和云开发，不显示成红色错误 -->
			<view v-if="unsupported" class="notice">
				<view class="notice-ico">🖥️</view>
				<text class="notice-title">当前是浏览器预览环境</text>
				<text class="notice-desc">H5 预览只能看界面，云开发数据库和微信身份都不可用，读不到系统列表。请在 HBuilderX 中改用「运行到小程序模拟器 → 微信开发者工具」。</text>
				<text class="notice-tip">数据存放在微信云开发，不需要额外配置服务器域名。</text>
			</view>

			<!-- 错误提示 -->
			<view v-if="errorText && !unsupported" class="error-card">
				<text class="error-title">数据加载失败</text>
				<text class="error-desc">{{ errorText }}</text>
				<view class="error-btn" hover-class="is-hover" @tap="reload">重新加载</view>
			</view>

			<!-- 首屏骨架 -->
			<view v-if="!unsupported && loading && cards.length === 0" class="skeleton-list">
				<view class="skeleton w-card" v-for="n in 2" :key="n"></view>
			</view>

			<!-- 空状态 -->
			<view v-else-if="!unsupported && cards.length === 0 && !errorText" class="empty">
				<view class="empty-ico">📡</view>
				<text class="empty-title">还没有单片机系统</text>
				<text class="empty-desc">点击右上角 ＋ 添加第一个系统，上传代码即可自动识别传感器与控制项</text>
				<view class="empty-btn" hover-class="is-hover" @tap="goAdd">添加系统</view>
			</view>

			<!-- 系统卡片 -->
			<view v-else-if="cards.length > 0" class="list">
				<view
					v-for="card in cards"
					:key="card.id"
					class="sys-card w-card"
					hover-class="is-hover"
					@tap="openSystem(card)"
				>
					<view class="card-head">
						<view class="card-title-wrap">
							<text class="card-title">{{ card.name }}</text>
							<text class="card-chip">{{ card.chip || 'MCU' }}</text>
						</view>
						<view class="status">
							<text v-if="card.alerting" class="alert-chip">警告</text>
							<view class="status-dot" :class="card.statusState"></view>
							<text class="status-text">{{ card.statusText }}</text>
						</view>
					</view>

					<text class="card-desc" v-if="card.description">{{ card.description }}</text>

					<view class="card-foot">
						<view class="meta">
							<text class="meta-item"><text class="meta-num">{{ card.sensorCount }}</text> 传感器</text>
							<text class="meta-sep">·</text>
							<text class="meta-item"><text class="meta-num">{{ card.controlCount }}</text> 控制</text>
						</view>
						<text class="meta-time">{{ card.lastText }}</text>
					</view>
				</view>

				<view class="list-foot">
					<text>下拉可刷新列表</text>
				</view>
			</view>
		</view>
	</view>
</template>

<script>
	import { listSystems } from '../../utils/api.js'
	import {
		ONLINE_WINDOW_MS,
		describeError,
		formatRelativeTime,
		getCapsuleInset,
		getStatusBarHeight,
		toTimestamp
	} from '../../utils/format.js'

	export default {
		data() {
			return {
				statusBarHeight: getStatusBarHeight(),
				capsuleInset: getCapsuleInset(),
				systems: [],
				loading: true,
				loaded: false,
				unsupported: false,
				errorText: ''
			}
		},
		computed: {
			cards() {
				// 在线状态直接来自 systems.last_report_at（设备每次上报时由云函数更新），
				// 不再需要额外查一遍 sensor_data 再聚合。
				const now = Date.now()
				return this.systems.map((item) => {
					const ts = toTimestamp(item.last_report_at)
					const online = ts > 0 && now - ts <= ONLINE_WINDOW_MS
					const hasReport = ts > 0
					// last_alert_acked 为 false 且有告警时间，说明还有未处理的告警
					const alerting = !!(item.last_alert_at && item.last_alert_acked === false)
					return {
						id: item.id,
						name: item.name || '未命名系统',
						chip: item.chip || '',
						description: item.description || '',
						sensorCount: (item.sensors && item.sensors.length) || 0,
						controlCount: (item.controls && item.controls.length) || 0,
						statusState: online ? 'on' : (hasReport ? 'off' : 'unknown'),
						statusText: online ? '在线' : (hasReport ? '离线' : '无数据'),
						lastText: hasReport ? formatRelativeTime(ts) + '更新' : '暂无上报',
						alerting,
						alertLevel: item.last_alert_level || ''
					}
				})
			},
			alertCards() {
				return this.cards.filter((card) => card.alerting)
			},
			alertCount() {
				return this.alertCards.length
			},
			onlineCount() {
				return this.cards.filter((card) => card.statusState === 'on').length
			},
			sensorTotal() {
				return this.cards.reduce((sum, card) => sum + card.sensorCount, 0)
			},
			controlTotal() {
				return this.cards.reduce((sum, card) => sum + card.controlCount, 0)
			}
		},
		onLoad() {
			this.loadData()
		},
		onShow() {
			// 从添加/详情页返回时静默刷新，首屏由 onLoad 负责
			if (this.loaded && !this.unsupported) this.loadData({ silent: true })
		},
		onPullDownRefresh() {
			if (this.unsupported) {
				uni.stopPullDownRefresh()
				return
			}
			this.loadData({ silent: true }).finally(() => uni.stopPullDownRefresh())
		},
		methods: {
			// onLoad 和 onShow 可能同时触发加载，这里合并成一次请求，避免后到的响应覆盖先到的
			loadData(options = {}) {
				if (this._pending) return this._pending
				this._pending = this.fetchData(options).finally(() => {
					this._pending = null
				})
				return this._pending
			},
			async fetchData(options = {}) {
				if (!options.silent) this.loading = true
				this.errorText = ''
				this.unsupported = false
				try {
					this.systems = await listSystems()
				} catch (e) {
					console.error('[index] load systems failed', e)
					this.systems = []
					if (e && e.code === 'UNSUPPORTED_PLATFORM') {
						this.unsupported = true
					} else {
						this.errorText = describeError(e)
					}
				} finally {
					this.loading = false
					this.loaded = true
				}
			},
			reload() {
				this.loadData()
			},
			goShare() {
				uni.navigateTo({ url: '/pages/share/share' })
			},
			goAdd() {
				uni.navigateTo({ url: '/pages/add/add' })
			},
			openSystem(card) {
				uni.navigateTo({ url: '/pages/detail/detail?id=' + encodeURIComponent(card.id) })
			},
			openFirstAlert() {
				const card = this.alertCards[0]
				if (card) this.openSystem(card)
			}
		}
	}
</script>

<style lang="scss">
	.page {
		min-height: 100vh;
		background: $wbg;
		padding-bottom: 40rpx;
		box-sizing: border-box;
	}

	.header {
		background: linear-gradient(180deg, #0d1424 0%, #0a0e17 100%);
		padding-bottom: 20rpx;
		position: sticky;
		top: 0;
		z-index: 10;
	}
	.header-inner {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 24rpx 32rpx 8rpx;
	}
	.brand {
		display: flex;
		align-items: center;
	}
	.brand-logo {
		width: 72rpx;
		height: 72rpx;
		border-radius: 20rpx;
		background: linear-gradient(135deg, $waccent, #7c5cff);
		color: #fff;
		font-size: 36rpx;
		font-weight: 700;
		display: flex;
		align-items: center;
		justify-content: center;
		margin-right: 20rpx;
	}
	.brand-text {
		display: flex;
		flex-direction: column;
	}
	.brand-title {
		font-size: 38rpx;
		font-weight: 700;
		color: $wtext;
	}
	.brand-sub {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 2rpx;
	}
	.header-add {
		width: 72rpx;
		height: 72rpx;
		border-radius: 50%;
		background: $waccent;
		display: flex;
		align-items: center;
		justify-content: center;
	}
	.add-icon {
		color: #0a0e17;
		font-size: 44rpx;
		font-weight: 700;
		line-height: 1;
	}

	.summary {
		display: flex;
		padding: 12rpx 32rpx 0;
	}
	.summary-item {
		flex: 1;
		display: flex;
		flex-direction: column;
		align-items: center;
		padding: 8rpx 0;
	}
	.summary-num {
		font-size: 32rpx;
		font-weight: 700;
		color: $wtext;
	}
	.summary-num.green {
		color: $waccent2;
	}
	.summary-label {
		font-size: 20rpx;
		color: $wtext2;
		margin-top: 4rpx;
	}

	.content {
		padding: 8rpx 32rpx 0;
	}

	.skeleton-list {
		padding-top: 16rpx;
	}
	.skeleton {
		height: 220rpx;
		margin-bottom: 24rpx;
		animation: pulse 1.2s ease-in-out infinite;
	}
	@keyframes pulse {
		0%, 100% { opacity: 0.35; }
		50% { opacity: 0.7; }
	}

	.notice {
		margin-top: 24rpx;
		padding: 40rpx 32rpx;
		border-radius: 16px;
		background: rgba(77, 163, 255, 0.06);
		border: 1px solid rgba(77, 163, 255, 0.25);
		display: flex;
		flex-direction: column;
	}
	.notice-ico {
		font-size: 64rpx;
		margin-bottom: 20rpx;
	}
	.notice-title {
		font-size: 30rpx;
		font-weight: 600;
		color: $wtext;
	}
	.notice-desc {
		margin-top: 12rpx;
		font-size: 24rpx;
		color: $wtext2;
		line-height: 1.7;
	}
	.notice-tip {
		margin-top: 16rpx;
		font-size: 22rpx;
		color: $waccent;
		line-height: 1.6;
	}

	.share-link {
		margin: 0 0 14rpx;
		text-align: right;
		font-size: 22rpx;
		color: #38bdf8;
	}
	.alert-banner {
		display: flex;
		align-items: center;
		margin-top: 16rpx;
		padding: 24rpx 28rpx;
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
		flex: 1;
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
	.alert-chip {
		font-size: 20rpx;
		color: #0a0e17;
		background: $wdanger;
		padding: 2rpx 10rpx;
		border-radius: 8rpx;
		margin-right: 12rpx;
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
		margin-top: 24rpx;
		align-self: flex-start;
		display: inline-block;
		font-size: 24rpx;
		color: $wtext;
		border: 1px solid $wline;
		border-radius: 30rpx;
		padding: 10rpx 32rpx;
	}

	.list {
		padding-top: 16rpx;
	}
	.sys-card {
		padding: 32rpx;
		margin-bottom: 24rpx;
	}
	.card-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}
	.card-title-wrap {
		display: flex;
		align-items: center;
		flex: 1;
		min-width: 0;
	}
	.card-title {
		font-size: 32rpx;
		font-weight: 600;
		color: $wtext;
		max-width: 340rpx;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.card-chip {
		font-size: 20rpx;
		color: $waccent;
		background: rgba(77, 163, 255, 0.12);
		padding: 4rpx 14rpx;
		border-radius: 8rpx;
		margin-left: 16rpx;
		flex-shrink: 0;
	}
	.status {
		display: flex;
		align-items: center;
		flex-shrink: 0;
	}
	.status-dot {
		width: 14rpx;
		height: 14rpx;
		border-radius: 50%;
		margin-right: 10rpx;
	}
	.status-dot.on {
		background: $waccent2;
		box-shadow: 0 0 10rpx rgba(110, 231, 183, 0.8);
	}
	.status-dot.off {
		background: #4a5568;
	}
	.status-dot.unknown {
		background: #33415a;
	}
	.status-text {
		font-size: 22rpx;
		color: $wtext2;
	}

	.card-desc {
		display: block;
		font-size: 24rpx;
		color: $wtext2;
		margin-top: 16rpx;
		line-height: 1.5;
		overflow: hidden;
		text-overflow: ellipsis;
		display: -webkit-box;
		-webkit-line-clamp: 2;
		-webkit-box-orient: vertical;
	}

	.card-foot {
		display: flex;
		align-items: center;
		justify-content: space-between;
		margin-top: 24rpx;
	}
	.meta {
		display: flex;
		align-items: center;
	}
	.meta-item {
		font-size: 22rpx;
		color: $wtext2;
	}
	.meta-num {
		font-size: 28rpx;
		font-weight: 700;
		color: $waccent;
	}
	.meta-sep {
		color: $wline;
		margin: 0 12rpx;
	}
	.meta-time {
		font-size: 20rpx;
		color: $wtext2;
	}

	.list-foot {
		text-align: center;
		font-size: 20rpx;
		color: $wtext2;
		padding: 24rpx 0 12rpx;
	}

	.empty {
		display: flex;
		flex-direction: column;
		align-items: center;
		padding-top: 160rpx;
	}
	.empty-ico {
		font-size: 100rpx;
		margin-bottom: 32rpx;
	}
	.empty-title {
		font-size: 32rpx;
		color: $wtext;
		font-weight: 600;
	}
	.empty-desc {
		font-size: 24rpx;
		color: $wtext2;
		margin-top: 16rpx;
		text-align: center;
		padding: 0 60rpx;
		line-height: 1.6;
	}
	.empty-btn {
		margin-top: 48rpx;
		background: $waccent;
		color: #0a0e17;
		font-weight: 600;
		padding: 20rpx 60rpx;
		border-radius: 40rpx;
	}

</style>
