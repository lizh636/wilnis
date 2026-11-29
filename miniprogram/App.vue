<script>
	import { ensureCloud } from './utils/cloud.js'

	export default {
		onLaunch() {
			// 提前初始化云开发，避免首屏请求时才发现环境没配好。
			// H5 预览没有云开发，这里静默跳过，页面会显示对应提示。
			try {
				ensureCloud()
			} catch (error) {
				console.warn('[App] cloud init skipped:', (error && error.message) || error)
			}
		}
	}
</script>

<style>
	page {
		background-color: #0a0e17;
		color: #e5ecf5;
		font-family: -apple-system, BlinkMacSystemFont, 'PingFang SC', 'Helvetica Neue', sans-serif;
	}

	/* 通用卡片 */
	.w-card {
		background: #111827;
		border: 1px solid #223045;
		border-radius: 16px;
	}

	/* 通用点按反馈（配合 hover-class 使用） */
	.is-hover {
		opacity: 0.8;
	}
</style>
