'use strict';
'require view';
'require dom';
'require poll';
'require zte-fttr.api as api';

/*
 * G7615 V1 optical diagnostics.
 *
 * Real measurements available on this platform:
 *   - UX3326 master BOSA DDM (1490nm TX power, bias, temperature, Vcc)
 *   - per-ONU SN, O5/OMCI state and management address (from xpondrv / DHCP)
 * Not exported by the current V1 mini-OLT stack: per-ONU receive power,
 * OLT burst RX power and ranging distance.  Those cells are shown as "--"
 * instead of inventing values.
 */
return view.extend({
	refreshSeq: 0,

	load: function() {
		api.ensureCss();
		return api.getDashboard();
	},

	renderContent: function(data, container) {
		var self = this;
		var olt = (data && data.olt) || {};
		var onus = (data && data.onus) || [];
		var bobChip = olt.bob_chip || 'UX3326';
		var calName = olt.cal_file || bobChip;
		var calPill = olt.calibrated ? api.pill('ok', calName + ' 校准已加载 (' + olt.cal_crc32 + ')') :
			(olt.hw_ready && olt.bob_id_ok === false) ? api.pill('warn', '未识别到 ' + bobChip + ' 芯片，下行激光保持关闭') :
			(olt.cal_loaded === false) ? api.pill('warn', '未找到可用的 ' + bobChip + ' 校准文件，下行激光保持关闭') :
			api.pill('warn', '未加载 ' + bobChip + ' 校准表');

		var numTxt = function(v, unit, digits) {
			var n = Number(v);
			if (v === null || v === undefined || v === '' || !isFinite(n))
				return '--';
			return n.toFixed(digits) + unit;
		};

		var budgetRows = onus.map(function(o) {
			var tx = Number(olt.tx_dbm);
			var rx = Number(o.onu_rx_dbm);
			var loss = (o.onu_rx_dbm !== null && o.onu_rx_dbm !== undefined && isFinite(tx) && isFinite(rx)) ?
				((tx - rx).toFixed(2) + ' dB') : '--';
			return E('tr', {}, [
				E('td', {}, [
					E('div', {}, [ o.display_name || o.alias || o.sn || '-' ]),
					E('div', { 'style': 'color:var(--zfttr-muted);font-size:12px;' }, [ o.model || '-' ])
				]),
				E('td', {}, o.online ? api.pill('ok', o.state || 'O5') : api.pill('muted', '离线')),
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, [ o.sn || '-' ]),
				E('td', { 'style': 'font-family:var(--zfttr-mono);' }, [ o.mgmt_ip || '--' ]),
				E('td', {}, [ olt.laser_on ? api.fmtDbm(olt.tx_dbm) : '已关断' ]),
				E('td', {}, [ E('span', {}, api.fmtDbm(o.onu_rx_dbm)), api.opticalFixMark(o) ]),
				E('td', {}, [ loss ])
			]);
		});

		return E('div', { 'class': 'zfttr-root' }, [
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('h3', { 'class': 'zfttr-title' }, [ '主网关 ' + bobChip + ' OLT 光模块 DDM 实时遥测' ]),
					calPill
				]),
				E('div', { 'class': 'zfttr-stats' }, [
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '1490nm 连续发光功率'), E('div', { 'class': 'zfttr-stat-v' }, olt.laser_on ? api.fmtDbm(olt.tx_dbm) : '已关断') ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '激光器偏置电流'), E('div', { 'class': 'zfttr-stat-v' }, numTxt(olt.bias_ma, ' mA', 2)) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, 'BOSA 模块温度'), E('div', { 'class': 'zfttr-stat-v' }, numTxt(olt.temp_c, ' °C', 1)) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '供电电压 Vcc'), E('div', { 'class': 'zfttr-stat-v' }, numTxt(olt.vcc_v, ' V', 3)) ])
				]),
				E('div', { 'class': 'zfttr-sub', 'style': 'margin-top:12px;' }, olt.laser_on ?
					'UX3326 正在发光：以上为从 I2C1 读取的真实 DDM 采样；页面每 5 秒刷新。' :
					'下行 1490nm 激光器当前关闭；DDM 读数反映关断状态。')
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [ E('h3', { 'class': 'zfttr-title' }, '分光支路光链路状态与主光猫 DDM') ]),
				E('div', { 'class': 'zfttr-sub', 'style': 'margin:-6px 0 10px;' }, '当前 G7615 V1 mini-OLT 栈只提供主光猫 UX3326 DDM 与从光猫 O5/OMCI/管理地址；从光猫收光、OLT 突发收光和测距距离未由原厂 xpondrv 暴露，因此显示为 --。'),
				E('div', { 'class': 'zfttr-table-wrap' }, [
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, '从光猫节点'), E('th', {}, 'PLOAM/OMCI 状态'), E('th', {}, '序列号 (SN)'),
							E('th', {}, '管理地址'), E('th', {}, '主光猫发光 (1490nm)'),
							E('th', {}, '从光猫收光 (ME 263)'), E('th', {}, '下行全程光衰')
						])),
						E('tbody', {}, budgetRows.length ? budgetRows : [
							E('tr', {}, E('td', { 'colspan': 7, 'style': 'text-align:center;color:var(--zfttr-muted);padding:16px;' }, '暂无从光猫光链路数据'))
						])
					])
				])
			])
		]);
	},

	render: function(data) {
		var container = E('div');
		var self = this;
		dom.content(container, this.renderContent(data, container));
		poll.add(function() {
			var seq = ++self.refreshSeq;
			return api.getDashboard().then(function(d) {
				if (seq === self.refreshSeq)
					dom.content(container, self.renderContent(d, container));
			});
		}, 5);
		return container;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
