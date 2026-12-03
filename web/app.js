// Pure browser JavaScript: no CDN, Chart.js, bundler, or Internet required.
(() => {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const charts = [
    { id: 'chart-temp', field: 'temperature' },
    { id: 'chart-humidity', field: 'humidity' },
    { id: 'chart-light', field: 'light' },
    { id: 'chart-rssi', field: 'rssi', unit: 'dBm' },
  ].map(setupChart);
  const tagColors = ['#8eaff0', '#df917c', '#80c4b0', '#d7b06f', '#c5a0e7', '#e78db1', '#9fc581', '#79c4df'];
  const dashPatterns = [[], [6, 4], [2, 4], [7, 3, 2, 3]];
  const tagStyles = new Map();
  const temperatureUnits = { reported: '', celsius: '°C', fahrenheit: '°F' };
  const detailedTime = new Intl.DateTimeFormat(undefined, {
    month: 'short', day: 'numeric', hour: 'numeric', minute: '2-digit', second: '2-digit', fractionalSecondDigits: 3,
  });

  let allReadings = [];
  let paused = false;
  let refreshing = false;
  let lastSuccess = 0;
  let totalPackets = 0;
  let rejectedPackets = null;

  const pretty = (value, digits = 1) =>
    Number.isFinite(value) ? Number(value).toFixed(digits) : '—';
  const timeOf = (ms) => new Date(ms).toLocaleTimeString([], {
    hour: '2-digit', minute: '2-digit', second: '2-digit',
  });

  function temperatureOf(reading, mode) {
    if (mode === 'reported') return reading.temperature;
    let celsius = reading.temperature;
    if (!reading.demo) {
      // The receiver prints the unsigned sensor word divided by 10.
      const raw = Math.round(reading.temperature * 10);
      if (raw < 0 || raw > 0xffff || raw === 0xffe || raw === 0xfff) return null;
      const signed = raw >= 0x8000 ? raw - 0x10000 : raw;
      celsius = signed / 16;
    }
    return mode === 'fahrenheit' ? celsius * 9 / 5 + 32 : celsius;
  }

  function selectedReadings() {
    const tag = $('tagSelect').value;
    const windowMs = Number($('rangeSelect').value) * 1000;
    const now = Date.now();
    return allReadings.filter((r) =>
      (!tag || r.tag === tag) && now - r.received_ms <= windowMs);
  }

  function latestSelected() {
    const tag = $('tagSelect').value;
    for (let i = allReadings.length - 1; i >= 0; i -= 1) {
      if (!tag || allReadings[i].tag === tag) return allReadings[i];
    }
    return null;
  }

  function setBadge(label, state) {
    const badge = $('feedBadge');
    badge.className = `status-chip ${state}`;
    if (badge.textContent !== label) badge.textContent = label;
  }

  function updateTagSelect() {
    const selected = $('tagSelect').value;
    const uniqueTags = [...new Set(allReadings.map((r) => r.tag))].sort();
    const previous = [...$('tagSelect').options].slice(1).map((o) => o.value);
    if (uniqueTags.join(',') === previous.join(',')) return;
    $('tagSelect').replaceChildren(new Option('All tags', ''));
    const activeTags = new Set(uniqueTags);
    for (const tag of tagStyles.keys()) {
      if (!activeTags.has(tag)) tagStyles.delete(tag);
    }
    const usedIndexes = new Set([...tagStyles.values()].map(({ index }) => index));
    let nextIndex = 0;
    uniqueTags.forEach((tag) => {
      $('tagSelect').add(new Option(`TX:${tag}`, tag));
      if (tagStyles.has(tag)) return;
      while (usedIndexes.has(nextIndex)) nextIndex += 1;
      const index = nextIndex++;
      tagStyles.set(tag, {
        index,
        color: tagColors[index % tagColors.length],
        dash: dashPatterns[Math.floor(index / tagColors.length) % dashPatterns.length],
      });
    });
    if (uniqueTags.includes(selected)) $('tagSelect').value = selected;
  }

  function renderMetrics(latest, mode) {
    $('metric-temp').textContent = latest ? pretty(temperatureOf(latest, mode), 2) : '—';
    $('metric-humidity').textContent = latest ? pretty(latest.humidity, 0) : '—';
    $('metric-light').textContent = latest ? pretty(latest.light, 0) : '—';
    $('metric-rssi').textContent = latest ? pretty(latest.rssi) : '—';
    $('packetCount').textContent = `${totalPackets.toLocaleString()} received`;
    const rejected = $('rejectedCount');
    rejected.hidden = rejectedPackets === null;
    if (rejectedPackets !== null) rejected.textContent = `${rejectedPackets.toLocaleString()} CRC rejected`;

    if (!lastSuccess) {
      setBadge('Connecting…', 'waiting');
    } else if (!latest) {
      setBadge('Waiting for tag', 'waiting');
    } else if (Date.now() - latest.received_ms > 6500) {
      setBadge('No recent packets', 'waiting');
    } else if (latest.demo) {
      setBadge('Demo data', 'demo');
    } else {
      setBadge('Live receiver', 'online');
    }
    $('lastUpdate').textContent = latest
      ? `Last packet: ${timeOf(latest.received_ms)} · TX:${latest.tag}`
      : 'No readings received yet';
  }

  function renderTable(rows, mode) {
    const tbody = $('packetRows');
    tbody.replaceChildren();
    const last = rows.slice(-8).reverse();
    if (!last.length) {
      const row = document.createElement('tr');
      const cell = document.createElement('td');
      cell.colSpan = 6;
      cell.className = 'empty-row';
      cell.textContent = 'Waiting for readings in this time window…';
      row.appendChild(cell);
      tbody.appendChild(row);
      return;
    }
    last.forEach((reading) => {
      const row = document.createElement('tr');
      [timeOf(reading.received_ms), `TX:${reading.tag}`, pretty(reading.rssi),
        pretty(temperatureOf(reading, mode), 2), pretty(reading.light, 0),
        pretty(reading.humidity, 0)].forEach((value, index) => {
          const cell = document.createElement('td');
          cell.textContent = value;
          if (index === 1) cell.className = 'tag-cell';
          row.appendChild(cell);
        });
      tbody.appendChild(row);
    });
  }

  function canvasLayout(canvas) {
    const rect = canvas.getBoundingClientRect();
    const scale = Math.min(2, window.devicePixelRatio || 1);
    const width = Math.max(1, rect.width);
    const height = Math.max(1, rect.height);
    canvas.width = Math.round(width * scale);
    canvas.height = Math.round(height * scale);
    const ctx = canvas.getContext('2d');
    ctx.scale(scale, scale);
    return { ctx, width, height };
  }

  function groupReadings(rows) {
    const groups = new Map();
    for (const reading of rows) {
      if (!groups.has(reading.tag)) groups.set(reading.tag, []);
      groups.get(reading.tag).push(reading);
    }
    return [...groups.keys()].sort().map((tag) => ({
      tag, readings: groups.get(tag), ...tagStyles.get(tag),
    }));
  }

  function renderTagLegend(groups) {
    const legend = $('tagLegend');
    legend.hidden = groups.length < 2;
    if (legend.hidden) return;
    const key = groups.map(({ tag, color, dash }) => `${tag}:${color}:${dash}`).join('|');
    if (legend.dataset.series === key) return;
    legend.dataset.series = key;
    legend.replaceChildren(...groups.map(({ tag, color, dash }) => {
      const item = document.createElement('li');
      const swatch = document.createElement('span');
      swatch.className = 'legend-swatch';
      swatch.style.borderColor = color;
      if (dash.length) swatch.style.borderTopStyle = 'dashed';
      item.append(swatch, `TX:${tag}`);
      return item;
    }));
  }

  function sameReading(first, second) {
    return Boolean(second && first.tag === second.tag && first.received_ms === second.received_ms &&
      first.source_ts === second.source_ts && first.rssi === second.rssi && first.light === second.light &&
      first.temperature === second.temperature && first.humidity === second.humidity && first.demo === second.demo);
  }

  function nearestPoint(points, x, y) {
    let nearest = null;
    let distance = Infinity;
    for (const point of points) {
      const squared = (point.x - x) ** 2 + (point.y - y) ** 2;
      if (squared < distance) {
        nearest = point;
        distance = squared;
      }
    }
    return nearest;
  }

  function renderInspection(chart) {
    const point = chart.hover
      ? nearestPoint(chart.points, chart.hover.x, chart.hover.y)
      : chart.points.find(({ reading }) => sameReading(reading, chart.pinned));
    chart.tooltip.hidden = !point;
    chart.marker.hidden = !point;
    if (!point) return;

    const value = Number(point.value.toPrecision(12));
    const label = chart.displayUnit ? `${value} ${chart.displayUnit}` : String(value);
    const details = `TX:${point.reading.tag} · ${detailedTime.format(point.reading.received_ms)}`;
    if (chart.tooltipValue.textContent !== label) chart.tooltipValue.textContent = label;
    if (chart.tooltipDetails.textContent !== details) chart.tooltipDetails.textContent = details;

    chart.marker.style.left = `${point.x}px`;
    chart.marker.style.top = `${point.y}px`;
    chart.marker.style.background = point.color;
    const width = chart.tooltip.offsetWidth;
    const height = chart.tooltip.offsetHeight;
    const left = Math.max(0, Math.min(point.x - width / 2, chart.canvas.clientWidth - width));
    const above = point.y - height - 8;
    const top = above >= 0 ? above : Math.min(point.y + 8, chart.canvas.clientHeight - height);
    chart.tooltip.style.left = `${left}px`;
    chart.tooltip.style.top = `${Math.max(0, top)}px`;
  }

  function setupChart(config) {
    const canvas = $(config.id);
    const tooltip = document.createElement('div');
    tooltip.className = 'chart-tooltip';
    tooltip.hidden = true;
    tooltip.setAttribute('role', 'status');
    const tooltipValue = document.createElement('strong');
    const tooltipDetails = document.createElement('span');
    tooltip.append(tooltipValue, tooltipDetails);
    const marker = document.createElement('span');
    marker.className = 'chart-point';
    marker.hidden = true;
    marker.setAttribute('aria-hidden', 'true');
    canvas.parentElement.append(tooltip, marker);

    const chart = { ...config, canvas, tooltip, tooltipValue, tooltipDetails, marker, points: [], hover: null, pinned: null };
    canvas.addEventListener('pointermove', (event) => {
      if (event.pointerType === 'touch') return;
      chart.hover = { x: event.offsetX, y: event.offsetY };
      renderInspection(chart);
    });
    canvas.addEventListener('pointerleave', () => {
      chart.hover = null;
      renderInspection(chart);
    });
    canvas.addEventListener('click', (event) => {
      const point = nearestPoint(chart.points, event.offsetX, event.offsetY);
      chart.pinned = point && !sameReading(point.reading, chart.pinned) ? point.reading : null;
      chart.hover = null;
      renderInspection(chart);
    });
    canvas.addEventListener('keydown', (event) => {
      if (event.key === 'Escape') {
        chart.pinned = null;
      } else if (chart.points.length && (event.key === 'ArrowLeft' || event.key === 'ArrowRight')) {
        const direction = event.key === 'ArrowRight' ? 1 : -1;
        const index = chart.points.findIndex(({ reading }) => sameReading(reading, chart.pinned));
        const last = chart.points.length - 1;
        const next = index < 0 ? (direction > 0 ? 0 : last) : Math.max(0, Math.min(last, index + direction));
        chart.pinned = chart.points[next].reading;
      } else {
        return;
      }
      event.preventDefault();
      chart.hover = null;
      renderInspection(chart);
    });
    return chart;
  }

  function drawSeries(ctx, points, color, dash, surface) {
    const first = points[0];
    const last = points[points.length - 1];
    ctx.strokeStyle = color;
    ctx.lineWidth = 2;
    ctx.setLineDash(dash);
    ctx.beginPath();
    ctx.moveTo(first.x, first.y);
    for (const point of points.slice(1)) ctx.lineTo(point.x, point.y);
    ctx.stroke();
    ctx.setLineDash([]);

    ctx.beginPath();
    ctx.arc(last.x, last.y, 3.5, 0, Math.PI * 2);
    ctx.fillStyle = color;
    ctx.fill();
    ctx.strokeStyle = surface;
    ctx.lineWidth = 1.5;
    ctx.stroke();
  }

  function drawChart(chart, groups, mode, startTime, endTime) {
    const { ctx, width, height } = canvasLayout(chart.canvas);
    const style = getComputedStyle(chart.canvas);
    const series = groups.map((group) => ({
      color: groups.length > 1 ? group.color : style.getPropertyValue('--series').trim(),
      dash: groups.length > 1 ? group.dash : [],
      readings: group.readings.map((reading) => ({
        reading, value: chart.field === 'temperature' ? temperatureOf(reading, mode) : reading[chart.field],
      })).filter(({ value }) => Number.isFinite(value)),
    }));
    const values = series.flatMap((group) => group.readings.map(({ value }) => value));
    chart.points = [];
    chart.displayUnit = chart.field === 'temperature' ? temperatureUnits[mode] : chart.unit;
    ctx.fillStyle = style.getPropertyValue('--muted').trim();
    ctx.font = '11px system-ui, sans-serif';
    ctx.textBaseline = 'middle';
    if (values.length === 0) {
      ctx.font = '13px system-ui, sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText('No readings in this window', width / 2, height / 2);
      renderInspection(chart);
      return;
    }

    const maxVal = Math.max(...values);
    const minVal = Math.min(...values);
    const margin = Math.max(0.5, (maxVal - minVal) * 0.12);
    const low = minVal - margin;
    const high = maxVal + margin;
    const decimals = high - low < 4 || Math.max(Math.abs(low), Math.abs(high)) < 100 ? 1 : 0;
    const ticks = Array.from({ length: 5 }, (_, step) => (high - ((high - low) * step) / 4).toFixed(decimals));
    const labelWidth = Math.max(...ticks.map((tick) => ctx.measureText(tick).width));
    const padding = { left: Math.ceil(labelWidth) + 10, right: 8, top: 10, bottom: 24 };
    const graphWidth = width - padding.left - padding.right;
    const graphHeight = height - padding.top - padding.bottom;
    if (graphWidth <= 0 || graphHeight <= 0) {
      renderInspection(chart);
      return;
    }

    ctx.strokeStyle = style.getPropertyValue('--grid-line').trim();
    ctx.lineWidth = 1;
    ctx.textAlign = 'right';
    ticks.forEach((tick, index) => {
      const y = padding.top + (graphHeight * index) / (ticks.length - 1);
      ctx.beginPath();
      ctx.moveTo(padding.left, y);
      ctx.lineTo(width - padding.right, y);
      ctx.stroke();
      ctx.fillText(tick, padding.left - 8, y);
    });

    ctx.textBaseline = 'alphabetic';
    const startLabel = timeOf(startTime);
    const endLabel = timeOf(endTime);
    if (startLabel === endLabel) {
      ctx.textAlign = 'center';
      ctx.fillText(startLabel, padding.left + graphWidth / 2, height - 6);
    } else {
      ctx.textAlign = 'left';
      ctx.fillText(startLabel, padding.left, height - 6);
      ctx.textAlign = 'right';
      ctx.fillText(endLabel, width - padding.right, height - 6);
    }

    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    const surface = style.getPropertyValue('--surface').trim();
    for (const group of series) {
      if (!group.readings.length) continue;
      const points = group.readings.map(({ reading, value }) => ({
        reading, value, color: group.color,
        x: padding.left + graphWidth * (startTime === endTime ? 0.5 : (reading.received_ms - startTime) / (endTime - startTime)),
        y: padding.top + graphHeight * (high - value) / (high - low),
      }));
      chart.points.push(...points);
      drawSeries(ctx, points, group.color, group.dash, surface);
    }
    chart.points.sort((first, second) => first.reading.received_ms - second.reading.received_ms);
    renderInspection(chart);
  }

  function updateAlert(latest) {
    const enabled = $('alertToggle').checked;
    const threshold = Number($('thresholdSlider').value);
    const output = $('thresholdValue');
    const valueLabel = `${threshold} dBm`;
    if (output.textContent !== valueLabel) output.textContent = valueLabel;
    const status = $('alertStatus');
    status.classList.remove('triggered');
    if (!enabled) {
      status.textContent = 'Threshold alert disabled';
    } else if (!latest || Date.now() - latest.received_ms > 6500) {
      status.textContent = 'Waiting for a fresh RSSI reading';
    } else if (latest.rssi > threshold) {
      status.textContent = `Threshold exceeded · ${pretty(latest.rssi)} dBm`;
      status.classList.add('triggered');
    } else {
      status.textContent = `Below threshold · ${pretty(latest.rssi)} dBm`;
    }
  }

  function render() {
    const rows = selectedReadings();
    const latest = latestSelected();
    const mode = $('temperatureSelect').value;
    const unit = temperatureUnits[mode];
    $('metricTempUnit').textContent = unit || 'Reported value';
    $('chartTempUnit').textContent = unit || 'Reported value';
    $('tableTempHeading').textContent = unit ? `Temp. (${unit})` : 'Temp.';
    renderMetrics(latest, mode);
    renderTable(rows, mode);

    const sorted = [...rows].sort((first, second) => first.received_ms - second.received_ms);
    const groups = groupReadings(sorted);
    renderTagLegend(groups);
    const startTime = sorted[0]?.received_ms;
    const endTime = sorted[sorted.length - 1]?.received_ms;
    charts.forEach((chart) => drawChart(chart, groups, mode, startTime, endTime));
    updateAlert(latest);
  }

  async function refresh() {
    if (paused || refreshing) return;
    refreshing = true;
    try {
      const response = await fetch('/api/readings', { cache: 'no-store' });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      const result = await response.json();
      allReadings = result.readings || [];
      totalPackets = result.total_packets || 0;
      rejectedPackets = Number.isSafeInteger(result.rejected_packets) ? result.rejected_packets : null;
      lastSuccess = Date.now();
      updateTagSelect();
      render();
    } catch (error) {
      setBadge('Server unavailable', 'waiting');
      $('lastUpdate').textContent = `Connection error: ${error.message}`;
    } finally {
      refreshing = false;
    }
  }

  function exportCsv() {
    const rows = selectedReadings();
    if (!rows.length) { window.alert('No readings in the selected time window.'); return; }
    const columns = ['received_ms', 'source_ts', 'tag', 'rssi', 'temperature', 'humidity', 'light', 'demo'];
    const csv = [columns.join(','), ...rows.map((row) => columns.map((key) => row[key]).join(','))].join('\n');
    const url = URL.createObjectURL(new Blob([csv], { type: 'text/csv;charset=utf-8' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = `pip-monitor-${new Date().toISOString().slice(0, 10)}.csv`;
    document.body.appendChild(link);
    link.click();
    link.remove();
    URL.revokeObjectURL(url);
  }

  $('tagSelect').addEventListener('change', render);
  $('rangeSelect').addEventListener('change', render);
  $('temperatureSelect').addEventListener('change', render);
  $('alertToggle').addEventListener('change', render);
  $('thresholdSlider').addEventListener('input', render);
  $('exportBtn').addEventListener('click', exportCsv);
  $('pauseBtn').addEventListener('click', () => {
    paused = !paused;
    $('pauseBtn').textContent = paused ? 'Resume' : 'Pause';
    if (!paused) refresh();
  });
  window.addEventListener('resize', render);
  refresh();
  setInterval(() => {
    if (!paused) refresh();
    else render();
  }, 1100);
})();
