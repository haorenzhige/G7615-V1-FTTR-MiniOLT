'use strict';
'require view';
'require dom';
'require poll';
'require ui';
'require zte-fttr.api as api';

return view.extend({
	busy: false,
	refreshSeq: 0,
	selectedSn: '',

	load: function() {
		api.ensureCss();
		return api.getDashboard();
	},

	openOnuModal: function(onu, container) {
		if (this.v1Mode)
			return this.openV1OnuModal(onu, container);

		var self = this;
		var aliasInput = E('input', {
			'class': 'zfttr-input',
			'type': 'text',
			'value': onu.alias || onu.sn
		});
		var wlCheck = E('input', {
			'type': 'checkbox',
			'checked': onu.whitelisted ? 'checked' : null
		});

		var uniRows = (onu.unis || []).map(function(u) {
			return E('tr', {}, [
				E('td', {}, 'UNI ' + u.port),
				E('td', {}, u.link ? api.pill('ok', u.speed_mbps + ' Mbps') : api.pill('muted', '未连接')),
				E('td', {}, u.vlan_id > 0 ? ('VLAN ' + u.vlan_id) : '透明桥接 (Untagged)')
			]);
		});

		var errEl = E('div', { 'class': 'alert-message danger', 'style': 'display:none;margin-bottom:10px;' });
		var webUrl = api.onuWebUrl(onu);

		/* ui.showModal() renders a string title as HTML; an array becomes text. */
		ui.showModal([ '从光猫节点详情 — ' + (onu.display_name || onu.alias || onu.sn) ], [
			E('div', { 'class': 'zfttr-modal' }, [
				errEl,
				E('div', { 'class': 'zfttr-form' }, [
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '设备 SN'), E('strong', {}, [ onu.sn ]) ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '终端型号 / GEM'), E('span', {}, [ (onu.model || '-') + ' (GEM: ' + (onu.data_gem || '-') + ')' ]) ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '双端光功率'), E('span', {}, [ '从光猫收光: ' + api.fmtDbm(onu.onu_rx_dbm) + ' / 主光猫突发收光: ' + api.fmtDbm(onu.olt_rx_dbm), api.opticalFixMark(onu) ]) ]),
					(onu.online && webUrl) ? E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '管理页面'),
						E('a', { 'href': webUrl, 'target': '_blank', 'rel': 'noopener noreferrer', 'style': 'font-family:var(--zfttr-mono);' }, [ webUrl ]) ]) : '',
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '房间/位置别名'), aliasInput ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '加入准入白名单'), wlCheck ])
				]),
				uniRows.length ? E('div', { 'class': 'zfttr-table-wrap', 'style': 'margin-top:12px;' }, [
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [ E('th', {}, '端口'), E('th', {}, '链路状态'), E('th', {}, 'VLAN 模式') ])),
						E('tbody', {}, uniRows)
					])
				]) : '',
				E('div', { 'class': 'zfttr-actions button-row', 'style': 'margin-top:16px;justify-content:flex-end;' }, [
					E('button', { 'type': 'button', 'class': 'btn zfttr-btn', 'click': ui.hideModal }, '取消'),
					onu.onu_id >= 0 ? E('button', {
						'type': 'button',
						'class': 'btn zfttr-btn zfttr-btn-danger',
						'click': function() {
							api.confirmModal(
								'重新注册从光猫（重测距）',
								'确认对从光猫 [' + (onu.display_name || onu.alias || onu.sn) + '] 重新注册并测距？从光猫不会重启，该房间网络将短暂中断。',
								'重新注册',
								function() {
									self.busy = true;
									return api.oltAction({ cmd: 'reboot_onu', onu_id: onu.onu_id }).then(function(res) {
										self.busy = false;
										self.refresh(container);
										return res;
									}).catch(function(err) {
										self.busy = false;
										throw err;
									});
								},
								function() {
									self.openOnuModal(onu, container);
								}
							);
						}
					}, '重新注册（重测距）') : '',
					E('button', {
						'type': 'button',
						'class': 'btn zfttr-btn zfttr-btn-primary',
						'click': function() {
							errEl.style.display = 'none';
							self.busy = true;
							api.saveOnu({
								sn: onu.sn,
								alias: aliasInput.value,
								whitelisted: wlCheck.checked
							}).then(function(res) {
								self.busy = false;
								if (res && res.ok === false) {
									errEl.textContent = res.error || '保存失败';
									errEl.style.display = '';
									return;
								}
								ui.hideModal();
								self.refresh(container);
							}).catch(function(err) {
								self.busy = false;
								errEl.textContent = (err && err.message) ? err.message : '保存失败';
								errEl.style.display = '';
							});
						}
					}, '保存设置')
				])
			])
		], 'cbi-modal');
	},

	/* G7615 V1 detail dialog: only the fields the mini-OLT stack really has. */
	openV1OnuModal: function(onu, container) {
		var self = this;
		var aliasInput = E('input', {
			'class': 'zfttr-input',
			'type': 'text',
			'value': onu.alias || ''
		});
		var modelInput = E('input', {
			'class': 'zfttr-input',
			'type': 'text',
			'value': onu.model || ''
		});
		var errEl = E('div', { 'class': 'alert-message danger', 'style': 'display:none;margin-bottom:10px;' });
		var webUrl = api.onuWebUrl(onu);
		var stateTone = onu.online ? 'ok' : 'muted';

		var lanRows = (onu.lan_devices || []).map(function(d) {
			return E('tr', {}, [
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, d.ip || '-'),
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, d.mac || '-'),
				E('td', {}, d.hostname || '-')
			]);
		});

		ui.showModal([ '从光猫节点详情 — ' + (onu.display_name || onu.alias || onu.sn) ], [
			E('div', { 'class': 'zfttr-modal' }, [
				errEl,
				E('div', { 'class': 'zfttr-form' }, [
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '设备 SN'), E('strong', { 'style': 'font-family:var(--zfttr-mono);' }, [ onu.sn || '-' ]) ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '设备型号'), modelInput ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '房间/位置别名'), aliasInput ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, 'PLOAM/OMCI 状态'), api.pill(stateTone, onu.state || (onu.online ? 'O5' : '离线')) ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '管理地址'), webUrl ?
						E('a', { 'href': webUrl, 'target': '_blank', 'rel': 'noopener noreferrer', 'style': 'font-family:var(--zfttr-mono);' }, onu.mgmt_ip || webUrl) :
						E('span', {}, onu.mgmt_ip || '--') ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, 'MAC 地址'), E('span', { 'style': 'font-family:var(--zfttr-mono);' }, [ onu.mgmt_mac || onu.mac || '--' ]) ]),
					E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '下行 GEM'), E('span', {}, 'GEM ' + String(onu.data_gem || 256)) ]),
					onu.eqd ? E('div', { 'class': 'zfttr-row' }, [ E('label', {}, '测距 EqD（原始值）'), E('span', { 'style': 'font-family:var(--zfttr-mono);' }, String(onu.eqd)) ]) : ''
				]),
				lanRows.length ? E('div', { 'class': 'zfttr-table-wrap', 'style': 'margin-top:12px;' }, [
					E('div', { 'class': 'zfttr-sub', 'style': 'padding:8px 10px 0;' }, '从光猫下 LAN 设备的 DHCP 租约'),
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [ E('th', {}, 'IP 地址'), E('th', {}, 'MAC 地址'), E('th', {}, '主机名') ])),
						E('tbody', {}, lanRows)
					])
				]) : '',
				E('div', { 'class': 'zfttr-sub', 'style': 'margin-top:12px;' }, '当前 G7615 V1 固件使用原厂 xpondrv 自动准入；从光猫收光、OLT 突发收光和光纤测距未由 mini-OLT 栈暴露。'),
				E('div', { 'class': 'zfttr-actions button-row', 'style': 'margin-top:16px;justify-content:flex-end;' }, [
					E('button', { 'type': 'button', 'class': 'btn zfttr-btn', 'click': ui.hideModal }, '关闭'),
					E('button', {
						'type': 'button',
						'class': 'btn zfttr-btn zfttr-btn-primary',
						'click': function() {
							errEl.style.display = 'none';
							self.busy = true;
							api.saveOnu({
								sn: onu.sn,
								alias: aliasInput.value,
								model: modelInput.value
							}).then(function(res) {
								self.busy = false;
								if (res && res.ok === false) {
									errEl.textContent = res.error || '保存失败';
									errEl.style.display = '';
									return;
								}
								ui.hideModal();
								self.refresh(container);
							}).catch(function(err) {
								self.busy = false;
								errEl.textContent = (err && err.message) ? err.message : '保存失败';
								errEl.style.display = '';
							});
						}
					}, '保存设置')
				])
			])
		], 'cbi-modal');
	},

	renderBody: function(data, container) {
		var self = this;
		if (!data || !data.supported) {
			return E('div', { 'class': 'zfttr-card' }, [
				E('h3', { 'class': 'zfttr-title' }, '当前机型未检测到 FTTR 下行伴随光模块'),
				E('p', { 'class': 'zfttr-sub' }, '本功能需要搭载 ZX279201 伴随 mini-OLT 与 UX3326/UX3326S 下行 BOSA 的 FTTR 主网关硬件（如 ZTE ZXHN G7615AV5、G100P-17N3）。')
			]);
		}

		self.v1Mode = !!data.v1_mode;
		var cfg = data.config || {};
		var fttrEnabled = cfg.enabled === true;
		var olt = data.olt || {};
		var up = data.upstream_pon || {};
		var dp = data.datapath || {};
		var upPath = api.upstreamPath(data);
		var onus = data.onus || [];
		var svcRunning = (data.v1_mode ? data.service_running === true : true);

		var rows = onus.map(function(o) {
			var tone = o.blocked ? 'err' : (o.online ? 'ok' : 'muted');
			var webUrl = api.onuWebUrl(o);
			return E('tr', {}, [
				E('td', {}, o.onu_id >= 0 ? ('#' + o.onu_id) : '-'),
				E('td', {}, E('strong', {}, [ o.display_name || o.alias || o.sn ])),
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, [ o.sn || '' ]),
				E('td', {}, [ o.model || '-' ]),
				E('td', {}, api.pill(tone, (!o.blocked && o.state === 'OFFLINE') ? api.offlineText(o.offline_reason) : o.state)),
				E('td', {}, (o.online && o.distance_m > 0) ? (o.distance_m.toFixed(1) + ' m') : '--'),
				E('td', {}, [ E('span', {}, api.fmtDbm(o.onu_rx_dbm)), api.opticalFixMark(o) ]),
				E('td', {}, api.fmtDbm(o.olt_rx_dbm)),
				E('td', {}, [
					E('button', {
						'type': 'button',
						'class': 'zfttr-btn',
						'click': function() {
							self.selectedSn = o.sn;
							self.openOnuModal(o, container);
						}
					}, '详情/编辑'),
					(o.online && webUrl) ? E('a', {
						'class': 'zfttr-btn',
						'style': 'margin-left:6px;',
						'href': webUrl,
						'target': '_blank',
						'rel': 'noopener noreferrer',
						'title': webUrl
					}, [ '管理页面' ]) : ''
				])
			]);
		});

		return E('div', { 'class': 'zfttr-root' }, [
			!fttrEnabled ? E('div', { 'class': 'zfttr-card', 'style': 'border-left:4px solid #64748b;' }, [
				E('h3', { 'class': 'zfttr-title' }, 'FTTR 下行光口默认已关闭（低功耗待机）'),
				E('div', { 'class': 'zfttr-sub' }, data.v1_mode ?
					'G7615 V1 下行 mini-OLT 服务已禁用，fttr0 无下行光输出。如需启用，请前往「从光猫准入与业务」勾选“启用 FTTR 下行光口”并保存。' :
					'ZX279201 下行 GPON OLT SerDes 与下行 BOSA 激光器已关断，fttr0 处于无载波隔离态，完全不影响 2.5G 网口 (lan1) 正常工作。如需启用，请前往「配置与准入」勾选“启用 FTTR 下行服务”并保存。')
			]) : '',
			(fttrEnabled && data.v1_mode && !svcRunning) ? E('div', { 'class': 'zfttr-card', 'style': 'border-left:4px solid #d97706;' }, [
				E('h3', { 'class': 'zfttr-title' }, '下行 mini-OLT 服务未运行（激光器已关闭）'),
				E('div', { 'class': 'zfttr-sub' }, '配置中已启用 FTTR 下行，但 g7615-miniolt / xpondrv 当前没有运行。点击右上方“开启下行激光器”会在后台启动 FPGA/UX3326 初始化与 xpondrv，约 30–60 秒后从光猫重新注册。')
			]) : '',
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('div', {}, [
						E('h3', { 'class': 'zfttr-title' }, '上联 ' + (up.mode || 'GPON').toUpperCase() + ' + 下行 FTTR 全光组网总览'),
						E('div', { 'class': 'zfttr-sub' }, '点击下方拓扑图中的任意从光猫节点可查看 UNI 网口状态并编辑房间名称')
					]),
					E('div', { 'class': 'zfttr-actions' }, [
						E('button', {
							'type': 'button',
							'class': 'zfttr-btn',
							'disabled': (!fttrEnabled || !svcRunning) ? 'disabled' : null,
							'click': function() {
								if (!fttrEnabled || !svcRunning)
									return;
								api.oltAction({ cmd: 'rescan', onu_id: -1 }).then(function() { self.refresh(container); });
							}
						}, '立即扫描从光猫'),
						E('button', {
							'type': 'button',
							'class': 'zfttr-btn ' + (olt.laser_on ? 'zfttr-btn-danger' : 'zfttr-btn-primary'),
							'disabled': !fttrEnabled ? 'disabled' : null,
							'click': function() {
								if (!fttrEnabled)
									return;
								var doLaser = function() {
									var cmd = olt.laser_on ? 'laser_off' : 'laser_on';
									self.busy = true;
									return api.oltAction({ cmd: cmd, onu_id: -1 }).then(function(res) {
										self.busy = false;
										self.refresh(container);
										return res;
									}).catch(function(err) {
										self.busy = false;
										throw err;
									});
								};
								if (olt.laser_on) {
									api.confirmModal('关闭下行激光器', data.v1_mode ?
										'确认关闭下行 FTTR 服务与 1490nm 激光器？该操作会停止 G7615 V1 的 mini-OLT 服务（xpondrv/OMCI 与激光），下挂从光猫将断纤；重新开启需约 30–60 秒完成初始化与注册。' :
										'确认关闭下行 1490nm 激光器？所有下挂 FTTR 从光猫将立即断纤下线。', '确认关闭', doLaser);
									return;
								}
								doLaser();
							}
						}, !fttrEnabled ? 'FTTR 服务未启用' : (olt.laser_on ? '关闭下行激光器' : '开启下行激光器'))
					])
				]),
				E('div', { 'class': 'zfttr-stats' }, [
					E('div', { 'class': 'zfttr-stat' }, [
						E('div', { 'class': 'zfttr-stat-k' }, '上联 PON 状态' + (up.chip ? (' (' + up.chip + ')') : '')),
						E('div', { 'class': 'zfttr-stat-v' }, (up.mode || 'GPON').toUpperCase() + ' · ' + (up.online ? '在线 (O5)' : (data.v1_mode ? (up.state || '未就绪') : '未就绪')))
					]),
					E('div', { 'class': 'zfttr-stat' }, [
						E('div', { 'class': 'zfttr-stat-k' }, '下行 1490nm 激光器'),
						E('div', { 'class': 'zfttr-stat-v' }, olt.laser_on ? ('发光中 (' + api.fmtDbm(olt.tx_dbm) + ')') : '已关断')
					]),
					E('div', { 'class': 'zfttr-stat' }, [
						E('div', { 'class': 'zfttr-stat-k' }, '在线 FTTR 从光猫'),
						E('div', { 'class': 'zfttr-stat-v' }, String(olt.online_count || 0) + ' / ' + String(onus.length) + ' 台')
					]),
					E('div', { 'class': 'zfttr-stat' }, [
						E('div', { 'class': 'zfttr-stat-k' }, data.v1_mode ? 'fttr0 累计流量' : 'fttr0 (UNI 56) 累计流量'),
						E('div', { 'class': 'zfttr-stat-v' }, '↓' + api.fmtBytes(dp.tx_bytes) + ' ↑' + api.fmtBytes(dp.rx_bytes))
					]),
					E('div', { 'class': 'zfttr-stat' }, [
						E('div', { 'class': 'zfttr-stat-k' }, '从光猫上行路径'),
						E('div', { 'class': 'zfttr-stat-v' }, api.pill(upPath.tone, upPath.text))
					])
				])
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('h3', { 'class': 'zfttr-title' }, '端到端光纤分光节点拓扑图（' + (up.mode || 'GPON').toUpperCase() + ' 上行 + FTTR 下行）'),
					dp.in_br_lan ? api.pill('ok', data.v1_mode ? 'fttr0 已桥接 br-lan · 0x0702/GEM256 软件转发' : 'fttr0 已桥接 br-lan · 0-CPU ZFP + SDT 0x0c 硬件加速') : api.pill('warn', 'fttr0 未加入 br-lan')
				]),
				E('div', { 'class': 'zfttr-topo-wrap' }, [
					api.renderTopologySvg(data, self.selectedSn, function(onu) {
						self.selectedSn = onu.sn;
						self.openOnuModal(onu, container);
					})
				])
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [ E('h3', { 'class': 'zfttr-title' }, '下挂 FTTR 从光猫列表') ]),
				data.v1_mode ? E('div', { 'class': 'zfttr-sub', 'style': 'margin:-6px 0 10px;' }, '当前 G7615 V1 mini-OLT 栈可读取 SN、O5/OMCI、管理地址与主光猫 DDM；从光猫收光、OLT 突发收光及光纤测距未由当前栈暴露，显示为 --。') : '',
				E('div', { 'class': 'zfttr-table-wrap' }, [
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, 'ID'), E('th', {}, '房间别名'), E('th', {}, '序列号 (SN)'),
							E('th', {}, '设备型号'), E('th', {}, 'PLOAM/OMCI 状态'), E('th', {}, '光纤测距'),
							E('th', {}, '从光猫收光'), E('th', {}, 'OLT 突发收光'), E('th', {}, '操作')
						])),
						E('tbody', {}, rows.length ? rows : [
							E('tr', {}, E('td', { 'colspan': 9, 'style': 'text-align:center;color:var(--zfttr-muted);padding:18px;' }, '暂未发现下挂 FTTR 从光猫'))
						])
					])
				])
			])
		]);
	},

	refresh: function(container) {
		if (this.busy)
			return Promise.resolve();
		var seq = ++this.refreshSeq;
		var self = this;
		return api.getDashboard().then(function(data) {
			if (seq !== self.refreshSeq || self.busy)
				return;
			dom.content(container, self.renderBody(data, container));
		});
	},

	render: function(data) {
		var container = E('div');
		var self = this;
		dom.content(container, this.renderBody(data, container));
		poll.add(function() { return self.refresh(container); }, 5);
		return container;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
