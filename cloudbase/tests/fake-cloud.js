/**
 * 测试专用的 wx-server-sdk 内存实现。
 *
 * 只覆盖云函数实际用到的 API：collection/doc/where/orderBy/limit/skip/get/add/update/remove、
 * command.neq / command.in、serverDate。目的是在没有云环境的情况下验证业务逻辑。
 */
const store = {}
const state = { openid: 'openid-alice', seq: 0 }

function coll(name) {
	if (!store[name]) store[name] = []
	return store[name]
}

function nextId() {
	state.seq += 1
	return 'id_' + state.seq
}

function matches(doc, cond) {
	return Object.keys(cond || {}).every((key) => {
		const expect = cond[key]
		if (expect && typeof expect === 'object' && expect.$op) {
			if (expect.$op === 'neq') return doc[key] !== expect.value
			if (expect.$op === 'in') return expect.value.indexOf(doc[key]) >= 0
			throw new Error('unsupported op ' + expect.$op)
		}
		return doc[key] === expect
	})
}

function query(name, cond = {}, opts = {}) {
	return {
		where(extra) {
			return query(name, { ...cond, ...extra }, opts)
		},
		orderBy(field, dir) {
			return query(name, cond, { ...opts, order: { field, dir } })
		},
		limit(n) {
			return query(name, cond, { ...opts, limit: n })
		},
		skip(n) {
			return query(name, cond, { ...opts, skip: n })
		},
		async get() {
			let rows = coll(name).filter((doc) => matches(doc, cond))
			if (opts.order) {
				const { field, dir } = opts.order
				rows = rows.slice().sort((a, b) => {
					const av = a[field]
					const bv = b[field]
					const at = av instanceof Date ? av.getTime() : av
					const bt = bv instanceof Date ? bv.getTime() : bv
					if (at === bt) return 0
					return (at > bt ? 1 : -1) * (dir === 'desc' ? -1 : 1)
				})
			}
			const start = opts.skip || 0
			const end = opts.limit === undefined ? undefined : start + opts.limit
			return { data: rows.slice(start, end).map((doc) => structuredClone(doc)) }
		},
		async update({ data }) {
			const rows = coll(name).filter((doc) => matches(doc, cond))
			rows.forEach((doc) => Object.assign(doc, data))
			return { stats: { updated: rows.length } }
		},
		async remove() {
			const before = coll(name).length
			store[name] = coll(name).filter((doc) => !matches(doc, cond))
			return { stats: { removed: before - store[name].length } }
		}
	}
}

const db = {
	async createCollection(name) {
		if (Object.prototype.hasOwnProperty.call(store, name)) {
			throw new Error('collection already exists: ' + name)
		}
		store[name] = []
		return { ok: true }
	},
	collection(name) {
		const base = query(name)
		base.add = async ({ data }) => {
			const _id = data._id || nextId()
			coll(name).push({ ...data, _id })
			return { _id }
		}
		base.doc = (id) => ({
			async get() {
				const found = coll(name).find((doc) => doc._id === id)
				if (!found) {
					const err = new Error('document.get:fail document with _id ' + id + ' does not exist')
					err.errCode = -1
					throw err
				}
				return { data: structuredClone(found) }
			},
			async set({ data }) {
				const idx = coll(name).findIndex((doc) => doc._id === id)
				if (idx >= 0) coll(name)[idx] = { ...data, _id: id }
				else coll(name).push({ ...data, _id: id })
				return { stats: { updated: 1 } }
			},
			async update({ data }) {
				const found = coll(name).find((doc) => doc._id === id)
				if (!found) throw new Error('document.update:fail document does not exist')
				Object.assign(found, data)
				return { stats: { updated: 1 } }
			},
			async remove() {
				const before = coll(name).length
				store[name] = coll(name).filter((doc) => doc._id !== id)
				return { stats: { removed: before - store[name].length } }
			}
		})
		return base
	},
	command: {
		neq: (value) => ({ $op: 'neq', value }),
		in: (value) => ({ $op: 'in', value })
	},
	serverDate: () => new Date()
}

const cloud = {
	DYNAMIC_CURRENT_ENV: '__dynamic__',
	init() {},
	database: () => db,
	getWXContext: () => ({ OPENID: state.openid, APPID: 'wxtest' })
}

module.exports = {
	cloud,
	store,
	state,
	reset() {
		Object.keys(store).forEach((key) => delete store[key])
		state.seq = 0
	}
}
