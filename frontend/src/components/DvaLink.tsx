import { Link } from 'react-router-dom';
import { HardDrive } from 'lucide-react';
import type { BlkptrInfo, DvaInfo } from '../api/types';

interface DvaLinkProps {
  dva: DvaInfo;
  index?: number;
  poolName?: string;
  bp?: BlkptrInfo;
  onInspectDva?: (dva: DvaInfo) => void;
}

export function buildDvaInspectUrl(poolName: string, dva: DvaInfo, bp?: BlkptrInfo): string {
  const params = new URLSearchParams();
  params.set('vdev', dva.vdev);
  params.set('offset', dva.offset_hex);
  params.set('psize', bp ? bp.psize : dva.asize);
  if (bp) {
    params.set('lsize', bp.lsize);
    params.set('compress', String(bp.compress_id));
    params.set('checksum', String(bp.checksum_id));
    params.set('expected', bp.checksum);
    params.set('byteorder', bp.byteorder);
    if (bp.is_gang || dva.gang) params.set('gang', '1');
    params.set('decompress', '1');
    params.set('verify', '1');
    if (bp.level > 0) params.set('indirect', '1');
  } else {
    params.set('verify', '1');
  }
  return `/pools/${encodeURIComponent(poolName)}/blocks?${params.toString()}`;
}

export function DvaLink({ dva, index, poolName, bp, onInspectDva }: DvaLinkProps) {
  const prefix = index !== undefined ? `DVA[${index}]=` : '';
  const label = `${prefix}<${dva.vdev}:${dva.offset_hex}:${dva.asize_hex}>${dva.gang ? ' (gang)' : ''}`;

  if (onInspectDva) {
    return (
      <button
        type="button"
        className="dva-pill"
        style={{ cursor: 'pointer' }}
        onClick={() => onInspectDva(dva)}
        title={`Inspect block at vdev ${dva.vdev}, offset ${dva.offset} B (${dva.offset_hex}), asize ${dva.asize} B`}
      >
        <HardDrive size={11} />
        <span>{label}</span>
      </button>
    );
  }

  if (poolName) {
    return (
      <span style={{ display: 'inline-flex', alignItems: 'center', gap: 4 }}>
        <Link
          to={buildDvaInspectUrl(poolName, dva, bp)}
          className="dva-pill"
          title={`Inspect block at vdev ${dva.vdev}, offset ${dva.offset} B (${dva.offset_hex}), asize ${dva.asize} B`}
        >
          <HardDrive size={11} />
          <span>{label}</span>
        </Link>
        <Link
          to={`/pools/${encodeURIComponent(poolName)}/vdevs?vdev=${encodeURIComponent(dva.vdev)}`}
          className="badge badge-neutral"
          style={{ textDecoration: 'none', fontSize: 10 }}
          title={`View vdev ${dva.vdev} in Vdev Topology`}
        >
          vdev {dva.vdev}
        </Link>
      </span>
    );
  }

  return (
    <span className="dva-pill">
      <HardDrive size={11} />
      <span>{label}</span>
    </span>
  );
}
