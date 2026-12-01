import type { HistogramBucket } from '../api/types';
import { formatBytes } from '../api/client';

interface HistogramChartProps {
  buckets: HistogramBucket[];
  title?: string;
  subtitle?: string;
  emptyMessage?: string;
  accentColor?: string;
}

export function HistogramChart({
  buckets,
  title,
  subtitle,
  emptyMessage = 'No free-space histogram buckets available.',
  accentColor = 'var(--accent)',
}: HistogramChartProps) {
  const counts = buckets.map((b) => Number(b.count));
  const maxCount = counts.reduce((acc, c) => (c > acc ? c : acc), 0);
  const totalSegments = counts.reduce((acc, c) => acc + (Number.isFinite(c) ? c : 0), 0);

  return (
    <div>
      {(title || subtitle) && (
        <div
          style={{
            display: 'flex',
            alignItems: 'baseline',
            justifyContent: 'space-between',
            gap: 12,
            marginBottom: 10,
            flexWrap: 'wrap',
          }}
        >
          {title && (
            <div style={{ fontWeight: 600, fontSize: 13.5, color: 'var(--text-primary)' }}>
              {title}
            </div>
          )}
          <div className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
            {subtitle ? `${subtitle} · ` : ''}
            {totalSegments.toLocaleString()} segment{totalSegments === 1 ? '' : 's'}
          </div>
        </div>
      )}

      {buckets.length === 0 || maxCount === 0 ? (
        <div
          style={{
            padding: '16px 12px',
            color: 'var(--text-muted)',
            fontSize: 12.5,
            background: 'var(--bg-canvas)',
            border: '1px solid var(--border)',
            borderRadius: 7,
          }}
        >
          {emptyMessage}
        </div>
      ) : (
        <div className="histo-wrap mono">
          {buckets.map((bucket) => {
            const countNum = Number(bucket.count);
            const pctWidth = maxCount > 0 ? (countNum / maxCount) * 100 : 0;
            const sharePct = totalSegments > 0 ? (countNum / totalSegments) * 100 : 0;
            const rangeLabel = `${formatBytes(bucket.min_bytes)} – ${formatBytes(bucket.max_bytes)}`;
            return (
              <div key={bucket.shift} className="histo-row" title={`2^${bucket.shift} (${rangeLabel}): ${bucket.count} free segments (${sharePct.toFixed(1)}%)`}>
                <span className="histo-shift">2^{bucket.shift}</span>
                <span className="histo-range">{rangeLabel}</span>
                <div className="histo-bar-track">
                  {countNum > 0 && (
                    <div
                      className="histo-bar-fill"
                      style={{
                        width: `${Math.max(1.5, pctWidth)}%`,
                        background: accentColor,
                      }}
                    />
                  )}
                </div>
                <span
                  className="histo-count"
                  style={{ color: countNum > 0 ? 'var(--text-primary)' : 'var(--text-muted)' }}
                >
                  {countNum.toLocaleString()}
                </span>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
