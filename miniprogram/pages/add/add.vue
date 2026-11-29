<template>
	<view class="page">
		<!-- 顶部导航 -->
		<view class="header" :style="{ paddingTop: statusBarHeight + 'px' }">
			<view class="header-inner" :style="{ paddingRight: capsuleInset + 'px' }">
				<view class="back" hover-class="is-hover" @tap="goBack">
					<text class="back-arrow">‹</text>
				</view>
				<text class="header-title">{{ step === 1 ? '添加系统' : '确认信息' }}</text>
				<view class="header-right">
					<text class="step-text">{{ step }}/2</text>
				</view>
			</view>
		</view>

		<view class="content">
			<!-- 步骤一：选择代码 -->
			<view v-if="step === 1">
				<view class="file-zone w-card" hover-class="is-hover" @tap="chooseFile">
					<template v-if="file">
						<view class="file-ico">✅</view>
						<text class="file-name">{{ file.name }}</text>
						<text class="file-sub">{{ fileSize }} · 点击重新选择</text>
					</template>
					<template v-else>
						<view class="file-ico">📄</view>
						<text class="file-tip">点击选择单片机代码文件</text>
						<text class="file-sub">支持 .c / .cpp / .h / .ino / .py / .txt</text>
					</template>
				</view>

				<view class="paste w-card">
					<text class="paste-label">或直接粘贴代码</text>
					<textarea
						class="paste-area"
						v-model="pastedCode"
						:maxlength="-1"
						placeholder="把 ESP32 / STM32 等代码粘贴到这里"
						placeholder-class="input-placeholder"
					/>
					<text class="paste-count" v-if="pastedCode.length">{{ pastedCode.length }} 字符</text>
				</view>

				<view class="analyze-btn" :class="{ disabled: !canAnalyze }" hover-class="is-hover" @tap="startAnalyze">
					<text>{{ analyzing ? analyzingText : '开始分析' }}</text>
				</view>

				<view class="template-card w-card" hover-class="is-hover" @tap="useLabTemplate">
					<view class="template-head">
						<text class="template-title">实验室环境监测模板</text>
						<text class="template-tag">推荐</text>
					</view>
					<text class="template-desc">预置温度、湿度、烟雾、火焰、水浸，以及排风 / 报警 / 断电控制；保存后在详情页配置巴法云主题。</text>
				</view>

				<view class="hint">
					<text class="hint-title">工作原理</text>
					<text class="hint-text">上传或粘贴代码后，代码会经云函数转交大模型，识别其中的传感器（温度、湿度、光照等）和可控执行器（LED、继电器、电机等），自动生成监控面板。代码只用于本次分析，不会存进数据库。</text>
				</view>
			</view>

			<!-- 步骤二：确认识别结果 -->
			<view v-else>
				<view class="result-head">
					<text class="result-title">分析完成</text>
					<text class="result-sub">确认识别结果，可手动修改后再保存</text>
				</view>

				<view class="field w-card">
					<text class="field-label">系统名称</text>
					<input class="field-input" v-model="form.name" placeholder="如：温室环境监控" placeholder-class="input-placeholder" />
				</view>
				<view class="field w-card">
					<text class="field-label">主控芯片</text>
					<input class="field-input" v-model="form.chip" placeholder="如 ESP32-WROOM-32 / STM32F103" placeholder-class="input-placeholder" />
				</view>
				<view class="field w-card">
					<text class="field-label">描述</text>
					<input class="field-input" v-model="form.description" placeholder="一句话描述（可选）" placeholder-class="input-placeholder" />
				</view>

				<view class="result-section">
					<view class="result-section-head">
						<text class="result-section-title">传感器（{{ form.sensors.length }}）</text>
						<text class="result-section-tip">key 供设备上报使用</text>
					</view>
					<view v-for="(s, i) in form.sensors" :key="s.key" class="result-item w-card">
						<view class="ri-fields">
							<input class="ri-input" v-model="s.label" placeholder="显示名称" placeholder-class="input-placeholder" />
							<text class="ri-key">{{ s.key }}</text>
						</view>
						<input class="ri-input tiny" v-model="s.unit" placeholder="单位" placeholder-class="input-placeholder" />
						<picker class="ri-picker" :range="sensorTypeLabels" :value="sensorTypeIndex(s)" @change="onSensorTypeChange(i, $event)">
							<text class="ri-picker-text">{{ sensorTypeLabel(s) }}</text>
						</picker>
						<view class="ri-del" hover-class="is-hover" @tap="removeSensor(i)">✕</view>
					</view>
					<view v-if="form.sensors.length === 0" class="ri-empty">未识别到传感器，可手动添加</view>
					<view class="ri-add" hover-class="is-hover" @tap="addSensor">＋ 添加传感器</view>
				</view>

				<view class="result-section">
					<view class="result-section-head">
						<text class="result-section-title">控制项（{{ form.controls.length }}）</text>
						<text class="result-section-tip">key 供设备指令使用</text>
					</view>
					<view v-for="(c, i) in form.controls" :key="c.key" class="result-item w-card">
						<view class="ri-fields">
							<input class="ri-input" v-model="c.label" placeholder="显示名称" placeholder-class="input-placeholder" />
							<text class="ri-key">{{ c.key }}</text>
						</view>
						<picker class="ri-picker" :range="controlTypeLabels" :value="controlTypeIndex(c)" @change="onControlTypeChange(i, $event)">
							<text class="ri-picker-text">{{ controlTypeLabel(c) }}</text>
						</picker>
						<input
							v-if="c.type === 'slider'"
							class="ri-input tiny"
							type="number"
							v-model="c.max"
							placeholder="上限"
							placeholder-class="input-placeholder"
						/>
						<view class="ri-del" hover-class="is-hover" @tap="removeControl(i)">✕</view>
					</view>
					<view v-if="form.controls.length === 0" class="ri-empty">未识别到控制项，可手动添加</view>
					<view class="ri-add" hover-class="is-hover" @tap="addControl">＋ 添加控制项</view>
				</view>

				<view class="submit-btn" :class="{ disabled: saving }" hover-class="is-hover" @tap="submit">
					<text>{{ saving ? '保存中…' : '确认添加' }}</text>
				</view>
				<view class="submit-hint">
					<text>保存后可在详情页查看设备上报的实时数据</text>
				</view>
			</view>
		</view>
	</view>
</template>

<script>
	import { analyzeSystemCode } from '../../utils/analyzer.js'
	import { createSystem } from '../../utils/api.js'
	import { describeError, formatBytes, getCapsuleInset, getStatusBarHeight } from '../../utils/format.js'

	const SENSOR_TYPES = [
		{ label: '数值', value: 'number' },
		{ label: '开关', value: 'boolean' },
		{ label: '文本', value: 'string' }
	]
	const CONTROL_TYPES = [
		{ label: '开关', value: 'switch' },
		{ label: '滑条', value: 'slider' },
		{ label: '按钮', value: 'button' }
	]
	const MAX_FILE_SIZE = 2 * 1024 * 1024

	export default {
		data() {
			return {
				statusBarHeight: getStatusBarHeight(),
				capsuleInset: getCapsuleInset(),
				step: 1,
				file: null,
				fileText: '',
				pastedCode: '',
				analyzing: false,
				analyzingText: '正在分析…',
				saving: false,
				sensorTypes: SENSOR_TYPES,
				controlTypes: CONTROL_TYPES,
				sensorTypeLabels: SENSOR_TYPES.map((item) => item.label),
				controlTypeLabels: CONTROL_TYPES.map((item) => item.label),
				form: {
					name: '',
					chip: '',
					description: '',
					sensors: [],
					controls: []
				}
			}
		},
		computed: {
			fileSize() {
				return formatBytes(this.file && this.file.size)
			},
			sourceName() {
				if (this.pastedCode.trim()) return '粘贴的代码'
				return (this.file && this.file.name) || '代码片段'
			},
			canAnalyze() {
				return !this.analyzing && !!(this.pastedCode.trim() || this.fileText || this.file)
			}
		},
		methods: {
			chooseFile() {
				if (this.analyzing) return
				// #ifdef MP-WEIXIN
				wx.chooseMessageFile({
					count: 1,
					type: 'file',
					extension: ['c', 'cpp', 'h', 'hpp', 'ino', 'py', 'txt', 'cxx'],
					success: (res) => {
						const picked = res.tempFiles && res.tempFiles[0]
						if (picked) this.useFile(picked)
					},
					fail: (err) => {
						if (err && err.errMsg && err.errMsg.indexOf('cancel') >= 0) return
						uni.showToast({ title: '选择文件失败', icon: 'none' })
					}
				})
				// #endif
				// #ifndef MP-WEIXIN
				uni.chooseFile({
					count: 1,
					success: (res) => {
						const picked = res.tempFiles && res.tempFiles[0]
						if (picked) this.useFile(picked)
					},
					fail: (err) => {
						if (err && err.errMsg && err.errMsg.indexOf('cancel') >= 0) return
						uni.showToast({ title: '选择文件失败', icon: 'none' })
					}
				})
				// #endif
			},
			useFile(picked) {
				if (picked.size && picked.size > MAX_FILE_SIZE) {
					uni.showModal({ title: '文件过大', content: '请选择小于 2MB 的代码文件', showCancel: false })
					return
				}
				this.file = picked
				this.fileText = ''
				const path = picked.path || picked.tempFilePath || picked.filePath || ''
				this.readFile(path).catch((error) => this.showReadError(error))
			},
			// 小程序必须用原生文件系统管理器读取；uni 的 API 会被自动 promisify
			readFile(path) {
				return new Promise((resolve, reject) => {
					const picked = this.file
					const done = (text) => {
						const content = String(text || '')
						if (!content) {
							reject(new Error('文件内容为空'))
							return
						}
						this.fileText = content
						resolve(content)
					}

					// 1) 小程序：原生文件系统
					let fs = null
					if (typeof wx !== 'undefined' && wx && typeof wx.getFileSystemManager === 'function') {
						fs = wx.getFileSystemManager()
					}
					if (fs && typeof fs.readFile === 'function' && path) {
						fs.readFile({
							filePath: path,
							encoding: 'utf8',
							success: (res) => done(res.data),
							fail: (err) => reject(new Error((err && err.errMsg) || '读取文件失败'))
						})
						return
					}

					// 2) 浏览器：优先 FileReader
					const blob = picked && picked.file ? picked.file : (picked && typeof picked.size === 'number' ? picked : null)
					if (blob && typeof FileReader !== 'undefined') {
						const reader = new FileReader()
						reader.onload = () => done(reader.result)
						reader.onerror = () => reject(new Error('读取文件失败'))
						reader.readAsText(blob, 'utf-8')
						return
					}

					// 3) 浏览器：blob:/data: 地址
					if (path && typeof fetch === 'function' && /^(blob:|data:|https?:)/i.test(path)) {
						fetch(path)
							.then((res) => res.text())
							.then(done)
							.catch(() => reject(new Error('读取文件失败')))
						return
					}

					reject(new Error('当前环境无法读取本地文件，可以改用粘贴代码'))
				})
			},
			showReadError(error) {
				uni.showModal({
					title: '文件读取失败',
					content: (error && error.message) || '请重新选择文件',
					showCancel: false
				})
			},
			// 实验室场景模板：key 与巴法云消息里的 key 对齐
			useLabTemplate() {
				if (this.analyzing) return
				this.form = {
					name: '实验室环境监测',
					chip: 'ESP32-S3',
					description: '温湿度、烟雾、火焰、水浸与本地应急联动',
					sensors: [
						{ key: 'temperature', label: '温度', unit: '℃', type: 'number' },
						{ key: 'humidity', label: '湿度', unit: '%', type: 'number' },
						{ key: 'smoke', label: '烟雾', unit: 'ppm', type: 'number' },
						{ key: 'flame', label: '火焰', unit: '', type: 'boolean' },
						{ key: 'water', label: '水浸', unit: '', type: 'boolean' },
						{ key: 'power_state', label: '断电状态', unit: '', type: 'boolean' },
						{ key: 'fan_state', label: '排风状态', unit: '%', type: 'number' }
					],
					controls: [
						{ key: 'fan', label: '排风', type: 'switch' },
						{ key: 'alarm', label: '声光报警', type: 'button' },
						{ key: 'power', label: '区域断电', type: 'switch' }
					]
				}
				this.step = 2
			},
			async startAnalyze() {
				// analyzing 既是 UI 状态也是并发锁：必须最先置位。
				// 否则选完文件后连点两次，两段 await readFile 都会进来，触发两次模型调用。
				if (this.analyzing || !this.canAnalyze) return
				this.analyzing = true
				this.analyzingText = '正在分析…'
				let timer = null
				try {
					if (!this.pastedCode.trim() && this.file && !this.fileText) {
						try {
							await this.readFile(this.file.path || this.file.tempFilePath || '')
						} catch (error) {
							this.showReadError(error)
							return
						}
					}

					const source = this.pastedCode.trim() || this.fileText
					if (!source) {
						uni.showToast({ title: '代码内容为空', icon: 'none' })
						return
					}

					// 云函数一次性返回结果，没有流式进度，用已等待秒数让用户知道没卡住
					const startedAt = Date.now()
					timer = setInterval(() => {
						this.analyzingText = '正在分析… 已等待 ' + Math.round((Date.now() - startedAt) / 1000) + ' 秒'
					}, 1000)

					try {
						const result = await analyzeSystemCode(source, this.sourceName)
						this.form = {
							name: result.name,
							chip: result.chip,
							description: result.description,
							sensors: result.sensors,
							controls: result.controls
						}
						this.step = 2
						if (result.sensors.length === 0 && result.controls.length === 0) {
							uni.showToast({ title: '未识别到明确内容，请手动添加', icon: 'none' })
						}
					} catch (error) {
						console.error('[add] analyze failed', error)
						uni.showModal({ title: '分析失败', content: describeError(error), showCancel: false })
					}
				} finally {
					if (timer) clearInterval(timer)
					this.analyzing = false
				}
			},
			nextKey(prefix, list) {
				const used = Object.create(null)
				list.forEach((item) => {
					if (item.key) used[item.key] = true
				})
				let index = list.length + 1
				while (used[prefix + '_' + index]) index += 1
				return prefix + '_' + index
			},
			addSensor() {
				this.form.sensors.push({
					key: this.nextKey('sensor', this.form.sensors),
					label: '',
					unit: '',
					type: 'number'
				})
			},
			removeSensor(index) {
				this.form.sensors.splice(index, 1)
			},
			addControl() {
				this.form.controls.push({
					key: this.nextKey('ctrl', this.form.controls),
					label: '',
					type: 'switch'
				})
			},
			removeControl(index) {
				this.form.controls.splice(index, 1)
			},
			sensorTypeIndex(sensor) {
				const index = this.sensorTypes.findIndex((item) => item.value === sensor.type)
				return index >= 0 ? index : 0
			},
			sensorTypeLabel(sensor) {
				return this.sensorTypes[this.sensorTypeIndex(sensor)].label
			},
			onSensorTypeChange(index, event) {
				const picked = this.sensorTypes[Number(event.detail.value)]
				if (picked) this.form.sensors[index].type = picked.value
			},
			controlTypeIndex(control) {
				const index = this.controlTypes.findIndex((item) => item.value === control.type)
				return index >= 0 ? index : 0
			},
			controlTypeLabel(control) {
				return this.controlTypes[this.controlTypeIndex(control)].label
			},
			onControlTypeChange(index, event) {
				const picked = this.controlTypes[Number(event.detail.value)]
				if (!picked) return
				const control = this.form.controls[index]
				control.type = picked.value
				if (picked.value === 'slider' && !control.max) control.max = 100
			},
			uniqueKey(raw, prefix, index, used) {
				const base = String(raw || '').trim() || prefix + '_' + (index + 1)
				let key = base
				let suffix = 2
				while (used[key]) {
					key = base + '_' + suffix
					suffix += 1
				}
				used[key] = true
				return key
			},
			cleanSensors() {
				const used = Object.create(null)
				return this.form.sensors
					.filter((item) => item.label && item.label.trim())
					.map((item, index) => ({
						key: this.uniqueKey(item.key, 'sensor', index, used),
						label: item.label.trim().slice(0, 40),
						unit: (item.unit || '').trim().slice(0, 16),
						type: item.type || 'number'
					}))
			},
			cleanControls() {
				const used = Object.create(null)
				return this.form.controls
					.filter((item) => item.label && item.label.trim())
					.map((item, index) => {
						const type = item.type || 'switch'
						const control = {
							key: this.uniqueKey(item.key, 'ctrl', index, used),
							label: item.label.trim().slice(0, 40),
							type
						}
						if (type === 'slider') {
							const max = Number(item.max)
							control.max = isFinite(max) && max > 0 ? Math.round(max) : 100
						}
						return control
					})
			},
			async submit() {
				if (this.saving) return
				const name = this.form.name.trim()
				if (!name) {
					uni.showToast({ title: '请输入系统名称', icon: 'none' })
					return
				}

				// 空显示名的条目会被 cleanSensors/cleanControls 丢掉，这里先拦一下，
				// 免得上报「至少保留一个传感器或控制项」时用户不知道为什么。
				const sensors = this.cleanSensors()
				const controls = this.cleanControls()
				if (sensors.length === 0 && controls.length === 0) {
					uni.showToast({ title: '至少填一个传感器或控制项的显示名', icon: 'none' })
					return
				}

				this.saving = true
				try {
					await createSystem({
						name,
						description: this.form.description.trim(),
						chip: this.form.chip.trim() || 'unknown',
						sensors,
						controls,
						code_file_path: this.file ? this.file.name : ''
					})
					uni.showToast({ title: '添加成功', icon: 'success' })
					// 成功后保持 saving 状态，防止 700ms 内重复提交
					setTimeout(() => {
						uni.navigateBack({ fail: () => uni.reLaunch({ url: '/pages/index/index' }) })
					}, 700)
				} catch (error) {
					console.error('[add] submit failed', error)
					this.saving = false
					uni.showModal({ title: '保存失败', content: describeError(error), showCancel: false })
				}
			},
			goBack() {
				if (this.step === 2) {
					this.step = 1
					return
				}
				uni.navigateBack({ fail: () => uni.reLaunch({ url: '/pages/index/index' }) })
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
	}
	.header-right {
		width: 64rpx;
		display: flex;
		justify-content: center;
	}
	.step-text {
		font-size: 22rpx;
		color: $wtext2;
	}

	.content {
		padding: 32rpx;
	}

	.file-zone {
		padding: 72rpx 40rpx;
		display: flex;
		flex-direction: column;
		align-items: center;
		justify-content: center;
		border-style: dashed;
	}
	.file-ico {
		font-size: 96rpx;
		margin-bottom: 24rpx;
	}
	.file-tip {
		font-size: 30rpx;
		color: $wtext;
		font-weight: 500;
	}
	.file-name {
		font-size: 28rpx;
		color: $wtext;
		font-weight: 500;
		max-width: 500rpx;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.file-sub {
		font-size: 22rpx;
		color: $wtext2;
		margin-top: 12rpx;
	}

	.paste {
		margin-top: 24rpx;
		padding: 24rpx 28rpx;
	}
	.paste-label {
		font-size: 24rpx;
		color: $wtext;
		font-weight: 500;
	}
	.paste-area {
		width: 100%;
		height: 260rpx;
		margin-top: 16rpx;
		padding: 20rpx;
		box-sizing: border-box;
		background: $wbg3;
		border-radius: 12rpx;
		font-size: 24rpx;
		color: $wtext;
		line-height: 1.6;
	}
	.paste-count {
		display: block;
		margin-top: 10rpx;
		font-size: 20rpx;
		color: $wtext2;
		text-align: right;
	}

	.analyze-btn {
		margin-top: 40rpx;
		background: $waccent;
		color: #0a0e17;
		text-align: center;
		font-size: 30rpx;
		font-weight: 600;
		padding: 26rpx 0;
		border-radius: 14rpx;
	}
	.analyze-btn.disabled {
		opacity: 0.4;
	}

	.template-card {
		margin-top: 24rpx;
		padding: 28rpx;
		border-style: dashed;
	}
	.template-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
	}
	.template-title {
		font-size: 28rpx;
		font-weight: 600;
		color: $wtext;
	}
	.template-tag {
		font-size: 20rpx;
		color: #0a0e17;
		background: $waccent2;
		padding: 2rpx 10rpx;
		border-radius: 8rpx;
	}
	.template-desc {
		display: block;
		margin-top: 12rpx;
		font-size: 22rpx;
		color: $wtext2;
		line-height: 1.6;
	}

	.hint {
		margin-top: 48rpx;
		display: flex;
		flex-direction: column;
	}
	.hint-title {
		font-size: 26rpx;
		color: $wtext;
		font-weight: 600;
		margin-bottom: 12rpx;
	}
	.hint-text {
		font-size: 24rpx;
		color: $wtext2;
		line-height: 1.6;
	}

	.result-head {
		margin-bottom: 32rpx;
	}
	.result-title {
		font-size: 40rpx;
		font-weight: 700;
		color: $wtext;
		display: block;
	}
	.result-sub {
		font-size: 24rpx;
		color: $wtext2;
		margin-top: 8rpx;
		display: block;
	}

	.field {
		padding: 24rpx 28rpx;
		margin-bottom: 20rpx;
	}
	.field-label {
		font-size: 22rpx;
		color: $wtext2;
		display: block;
		margin-bottom: 8rpx;
	}
	.field-input {
		width: 100%;
		font-size: 30rpx;
		color: $wtext;
		height: 44rpx;
	}

	.result-section {
		margin-top: 32rpx;
	}
	.result-section-head {
		display: flex;
		align-items: baseline;
		justify-content: space-between;
		margin-bottom: 16rpx;
	}
	.result-section-title {
		font-size: 28rpx;
		font-weight: 600;
		color: $wtext;
	}
	.result-section-tip {
		font-size: 20rpx;
		color: $wtext2;
	}
	.result-item {
		display: flex;
		align-items: center;
		padding: 20rpx 24rpx;
		margin-bottom: 16rpx;
	}
	.ri-fields {
		flex: 1;
		min-width: 0;
		display: flex;
		flex-direction: column;
	}
	.ri-input {
		width: 100%;
		font-size: 28rpx;
		color: $wtext;
		height: 44rpx;
	}
	.ri-key {
		font-size: 18rpx;
		color: $wtext2;
		margin-top: 6rpx;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.ri-input.tiny {
		flex: 0 0 100rpx;
		width: 100rpx;
		height: 56rpx;
		margin-left: 12rpx;
		padding: 0 12rpx;
		box-sizing: border-box;
		background: $wbg3;
		border-radius: 8rpx;
		font-size: 24rpx;
	}
	.ri-picker {
		flex: 0 0 120rpx;
		margin-left: 12rpx;
		padding: 14rpx 0;
		background: $wbg3;
		border-radius: 8rpx;
		text-align: center;
	}
	.ri-picker-text {
		font-size: 24rpx;
		color: $waccent;
	}
	.ri-del {
		width: 48rpx;
		height: 48rpx;
		margin-left: 8rpx;
		display: flex;
		align-items: center;
		justify-content: center;
		color: $wdanger;
		font-size: 26rpx;
		flex-shrink: 0;
	}
	.ri-empty {
		font-size: 24rpx;
		color: $wtext2;
		padding: 20rpx 0;
		text-align: center;
	}
	.ri-add {
		font-size: 26rpx;
		color: $waccent;
		padding: 16rpx 0;
		text-align: center;
	}

	.submit-btn {
		margin-top: 40rpx;
		background: $waccent;
		color: #0a0e17;
		text-align: center;
		font-size: 30rpx;
		font-weight: 600;
		padding: 26rpx 0;
		border-radius: 14rpx;
	}
	.submit-btn.disabled {
		opacity: 0.4;
	}
	.submit-hint {
		margin-top: 20rpx;
		text-align: center;
		font-size: 20rpx;
		color: $wtext2;
	}

	.input-placeholder {
		color: #5a6a80;
	}

</style>
