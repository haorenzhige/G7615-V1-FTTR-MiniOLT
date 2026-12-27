'use strict';
'require view';
'require dom';
'require ui';
'require zte-fttr.api as api';

/*
 * G7615 V1 provisioning page.
 *
 * The original AV5 page configures zte-fttrd (LOID auth, whitelist, DBA,
 * management VLAN, IPTV).  This firmware runs the separate g7615-miniolt
 * stack with the vendor xpondrv and a single fixed GEM 256, so only the
 * service enable switch and fttr0 br-lan membership are tunable here.
 */
return view.extend({
	busy: false,

	load: function() {
		api.ensureCss();
		return api.getDashboard();
	},

	reloadView: function(container) {
		var self = this;
		return api.getDashboard().then(function(d) {
			dom.content(container, self.renderBody(d, container));
		});
	},

	renderBody: function(data, container) {
		var self = this;
		var cfg = (data && data.config) || {};
		var olt = (data && data.olt) || {};
		var dp = (data && data.datapath) || {};
		var up = (data && data.upstream_pon) || {};
		var onus = (data && data.onus) || [];
		var upPath = api.upstreamPath(data);
		var svcRunning = data && data.service_running === true;

		var enInput = E('input', { 'type': 'checkbox', 'checked': cfg.enabled === true ? 'checked' : null });
		var brInput = E('input', { 'type': 'checkbox', 'checked': cfg.auto_bridge !== false ? 'checked' : null });

		var row = function(label, node) {
			return E('div', { 'class': 'zfttr-row' }, [ E('label', {}, label), node ]);
		};
		var check = function(input, text) {
			return E('label', { 'style': 'display:flex;align-items:center;gap:8px;font-size:12.5px;color:var(--zfttr-muted);' }, [ input, ' ' + text ]);
		};

		var onuRows = onus.map(function(o) {
			var url = api.onuWebUrl(o);
			return E('tr', {}, [
				E('td', {}, o.onu_id >= 0 ? ('#' + o.onu_id) : '-'),
				E('td', {}, [ E('strong', {}, o.display_name || o.alias || o.model || '-') ]),
				E('td', {}, [ o.model || '-' ]),
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, [ o.sn || '-' ]),
				E('td', {}, api.pill(o.online ? 'ok' : 'muted', o.state || (o.online ? 'O5' : '离线'))),
				E('td', {}, url ? E('a', { 'href': url, 'target': '_blank', 'rel': 'noopener noreferrer', 'style': 'font-family:var(--zfttr-mono);' }, [ o.mgmt_ip || url ]) : (o.mgmt_ip || '--'))
			]);
		});

		var save = function() {
			if (self.busy)
				return Promise.resolve();
			self.busy = true;
			return api.setGlobal({
				enabled: enInput.checked,
				auto_bridge: brInput.checked
			}).then(function(res) {
				self.busy = false;
				if (res && res.ok === false) {
					ui.addTimeLimitedNotification(null, E('p', {}, [ res.error || '配置保存失败' ]), 4500, 'danger');
					return res;
				}
				var msg = (res && res.restarted) ?
					'设置已保存，下行 mini-OLT 服务正在后台重启（约 30–60 秒恢复）' :
					'FTTR 下行配置已保存';
				ui.addTimeLimitedNotification(null, E('p', {}, [ msg ]), 4500, 'notice');
				window.setTimeout(function() {
					self.reloadView(container);
				}, (res && res.restarted) ? 4000 : 1200);
				return res;
			}).catch(function(err) {
				self.busy = false;
				ui.addTimeLimitedNotification(null, E('p', {}, [ (err && err.message) ? err.message : String(err) ]), 4500, 'danger');
			});
		};

		return E('div', { 'class': 'zfttr-root' }, [
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('div', {}, [
						E('h3', { 'class': 'zfttr-title' }, 'G7615 V1 下行 FTTR mini-OLT 服务配置'),
						E('div', { 'class': 'zfttr-sub' }, '启用/停用下行 mini-OLT 服务，并控制 fttr0 是否自动加入 br-lan。本固件使用原厂 xpondrv + FPGA mini-OLT，不使用 AV5 的 zte-fttrd 业务配置。')
					]),
					svcRunning ? api.pill('ok', '服务运行中') : api.pill('muted', '服务已停止')
				]),
				E('div', { 'class': 'zfttr-form' }, [
					row('启用 FTTR 下行光口', check(enInput, '开机运行 g7615-miniolt：加载 FPGA 位流、初始化 UX3326、启动 xpondrv 并开启 1490nm 下行激光')),
					row('自动桥接 fttr0 至 br-lan', check(brInput, '将 fttr0 挂入 br-lan，使从光猫 LAN 与管理流量和主网关局域网二层互通')),
					row('当前服务状态', E('span', {}, [
						svcRunning ? 'supervisor / heartbeat / xpondrv 运行中' : '未运行（不发光）',
						' · ',
						api.pill(upPath.tone, upPath.text)
					])),
					row('下行 1490nm 激光器', E('span', {}, olt.laser_on ? ('发光中 · ' + api.fmtDbm(olt.tx_dbm)) : '已关断')),
					row('上联 PON', E('span', {}, (up.mode || 'gpon').toUpperCase() + ' · ' + (up.online ? '在线 (O5)' : (up.state || '未就绪')))),
					row('fttr0 桥接状态', E('span', {}, dp.in_br_lan ? '已加入 br-lan' : (dp.netdev_present ? '存在但未加入 br-lan' : '网口不存在'))),
					row('下挂从光猫', E('span', {}, String(olt.online_count || 0) + ' / ' + String(onus.length) + ' 台在线')),
					E('div', { 'class': 'zfttr-sub', 'style': 'margin:6px 0 10px;' }, '提示：启用/停用或切换自动桥接会重启 g7615-miniolt 服务，下挂从光猫将重新注册，约需 30–60 秒；重启期间 1490nm 下行激光会关闭。'),
					E('div', { 'class': 'zfttr-actions' }, [
						E('button', {
							'type': 'button',
							'class': 'zfttr-btn zfttr-btn-primary',
							'click': function(ev) {
								var btn = ev.currentTarget;
								if (cfg.enabled === true && !enInput.checked) {
									api.confirmModal(
										'停用下行 FTTR 服务',
										'确认停用 G7615 V1 下行 mini-OLT 服务并关闭 1490nm 激光器？下挂从光猫将断纤；之后需要重新启用并等待约 30–60 秒初始化。',
										'确认停用',
										function() { if (btn) btn.disabled = true; return save(); }
									);
									return;
								}
								if (btn) btn.disabled = true;
								save().then(function() {
									if (btn) btn.disabled = false;
								});
							}
						}, '保存并应用')
					])
				])
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('div', {}, [
						E('h3', { 'class': 'zfttr-title' }, '下挂 FTTR 从光猫'),
						E('div', { 'class': 'zfttr-sub' }, '当前 V1 mini-OLT 固定单从光猫、GEM 256，由 xpondrv 自动发现并注册，无需白名单或 LOID 认证；房间别名与型号可在「概览与光缆拓扑」点击节点后编辑。')
					]),
					E('button', {
						'type': 'button',
						'class': 'zfttr-btn',
						'click': function() { self.reloadView(container); }
					}, '刷新状态')
				]),
				E('div', { 'class': 'zfttr-table-wrap' }, [
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, 'ID'), E('th', {}, '房间别名'), E('th', {}, '设备型号'),
							E('th', {}, '序列号 (SN)'), E('th', {}, 'PLOAM/OMCI 状态'), E('th', {}, '管理地址')
						])),
						E('tbody', {}, onuRows.length ? onuRows : [
							E('tr', {}, E('td', { 'colspan': 6, 'style': 'text-align:center;color:var(--zfttr-muted);padding:16px;' }, '暂无已登记从光猫'))
						])
					])
				])
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [ E('h3', { 'class': 'zfttr-title' }, 'V1 mini-OLT 与 AV5 zte-fttrd 功能边界') ]),
				E('div', { 'class': 'zfttr-sub', 'style': 'line-height:1.7;' }, [
					E('div', {}, '· 本固件为 G7615 V1（ZX279132 + XC7A100T FPGA + UX3326）专用：原厂 ARM32 xpondrv 负责 OMCI/PLOAM，fttr0 以 0x0702/GEM256 软件桥接到 br-lan，不经过 NPU 硬件转发。'),
					E('div', {}, '· 当前不提供 AV5 页面中的以下功能：LOID 认证、SN 白名单、管理 VLAN、硬件 DBA 策略、IPTV VLAN 下发、从光猫隔离/重启、每从光猫收光与测距读取、多从光猫并发。'),
					E('div', {}, '· 可查看的真实数据：上游 PON 状态/光模块（GN28L95）、主光猫 UX3326 DDM（1490nm 发光、偏置、温度、电压）、从光猫 SN、O5/OMCI 标志、管理地址/MAC、fttr0 流量与桥接状态。'),
					E('div', {}, '· 详细光功率遥测位于左侧「光路遥测与诊断」；所有页面均实时读取当前设备，不显示模拟数据或以 -- 明确标注未暴露项。')
				])
			])
		]);
	},

	render: function(data) {
		var container = E('div');
		dom.content(container, this.renderBody(data, container));
		return container;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
