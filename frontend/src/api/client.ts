import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import type {
  BlkptrInfo,
  BlockReadRequest,
  BlockReadResponse,
  LabelInspection,
  LogSpacemapEntriesResponse,
  MetaslabSpacemapResponse,
  ObjectBlocksResponse,
  ObjectDetailResponse,
  ObjectListResponse,
  PathResolveResponse,
  PoolDatasetsResponse,
  PoolListResponse,
  PoolLogSpacemapsResponse,
  PoolSummary,
  VdevMetaslabsResponse,
  VdevNode,
  VdevTreeResponse,
} from './types';

async function apiFetch<T>(url: string, init?: RequestInit): Promise<T> {
  const res = await fetch(url, {
    headers: { 'Content-Type': 'application/json', ...(init?.headers ?? {}) },
    ...init,
  });
  if (!res.ok) {
    let message = `HTTP ${res.status}`;
    try {
      const data = (await res.json()) as { error?: string };
      if (data.error) message = data.error;
    } catch {
      // ignore JSON parse failure
    }
    throw new Error(message);
  }
  return (await res.json()) as T;
}

export function usePools(searchDir?: string, cachefile?: string) {
  const params = new URLSearchParams();
  if (searchDir) params.set('search_dir', searchDir);
  if (cachefile) params.set('cachefile', cachefile);
  const qs = params.toString() ? `?${params.toString()}` : '';

  return useQuery({
    queryKey: ['pools', searchDir ?? '', cachefile ?? ''],
    queryFn: () => apiFetch<PoolListResponse>(`/api/v1/pools${qs}`),
  });
}

export function useOpenPool() {
  const qc = useQueryClient();
  return useMutation({
    mutationFn: (body: { name: string; search_dir?: string; cachefile?: string }) =>
      apiFetch<PoolSummary>('/api/v1/pools/open', {
        method: 'POST',
        body: JSON.stringify(body),
      }),
    onSuccess: (data) => {
      qc.invalidateQueries({ queryKey: ['pools'] });
      qc.setQueryData(['pool-summary', data.name], data);
    },
  });
}

export function useClosePool() {
  const qc = useQueryClient();
  return useMutation({
    mutationFn: (pool: string) =>
      apiFetch<{ pool: string; closed: boolean }>(
        `/api/v1/pools/${encodeURIComponent(pool)}`,
        { method: 'DELETE' }
      ),
    onSuccess: () => {
      qc.invalidateQueries({ queryKey: ['pools'] });
    },
  });
}

export function usePoolSummary(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-summary', pool ?? ''],
    queryFn: () =>
      apiFetch<PoolSummary>(`/api/v1/pools/${encodeURIComponent(pool!)}/summary`),
    enabled: Boolean(pool),
  });
}

export function usePoolVdevs(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-vdevs', pool ?? ''],
    queryFn: () =>
      apiFetch<VdevTreeResponse>(`/api/v1/pools/${encodeURIComponent(pool!)}/vdevs`),
    enabled: Boolean(pool),
  });
}

export function usePoolDatasets(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-datasets', pool ?? ''],
    queryFn: () =>
      apiFetch<PoolDatasetsResponse>(`/api/v1/pools/${encodeURIComponent(pool!)}/datasets`),
    enabled: Boolean(pool),
  });
}

export function useObjsetObjects(
  pool: string | undefined,
  objsetId: string | undefined,
  opts: { after?: string; limit?: number; type?: string } = {}
) {
  const params = new URLSearchParams();
  if (opts.after) params.set('after', opts.after);
  if (opts.limit) params.set('limit', String(opts.limit));
  if (opts.type && opts.type.trim()) params.set('type', opts.type.trim());
  const qs = params.toString() ? `?${params.toString()}` : '';

  return useQuery({
    queryKey: [
      'objset-objects',
      pool ?? '',
      objsetId ?? '',
      opts.after ?? '',
      opts.limit ?? 100,
      opts.type?.trim() ?? '',
    ],
    queryFn: () =>
      apiFetch<ObjectListResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/objsets/${encodeURIComponent(objsetId!)}/objects${qs}`
      ),
    enabled: Boolean(pool && objsetId !== undefined && objsetId !== ''),
  });
}

export function useObjsetObject(
  pool: string | undefined,
  objsetId: string | undefined,
  objId: string | undefined
) {
  return useQuery({
    queryKey: ['objset-object', pool ?? '', objsetId ?? '', objId ?? ''],
    queryFn: () =>
      apiFetch<ObjectDetailResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/objsets/${encodeURIComponent(objsetId!)}/objects/${encodeURIComponent(objId!)}`
      ),
    enabled: Boolean(pool && objsetId !== undefined && objId !== undefined),
  });
}

export function useResolvePath(
  pool: string | undefined,
  objsetId: string | undefined,
  path: string | undefined
) {
  return useQuery({
    queryKey: ['resolve-path', pool ?? '', objsetId ?? '', path ?? ''],
    queryFn: () =>
      apiFetch<PathResolveResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/objsets/${encodeURIComponent(objsetId!)}/resolve?path=${encodeURIComponent(path!)}`
      ),
    enabled: Boolean(pool && objsetId !== undefined && path !== undefined && path.length > 0),
    retry: false,
  });
}

export function useLabels(path: string | undefined) {
  return useQuery({
    queryKey: ['labels', path ?? ''],
    queryFn: () =>
      apiFetch<LabelInspection>(`/api/v1/labels?path=${encodeURIComponent(path!)}`),
    enabled: Boolean(path && path.trim().length > 0),
  });
}

export function useObjectBlocks(
  pool: string | undefined,
  objsetId: string | undefined,
  objId: string | undefined,
  opts: {
    level?: number;
    blkid?: string;
    offset?: number;
    limit?: number;
    includeHoles?: boolean;
    enabled?: boolean;
  } = {}
) {
  const params = new URLSearchParams();
  if (opts.level !== undefined) params.set('level', String(opts.level));
  if (opts.blkid !== undefined) params.set('blkid', opts.blkid);
  if (opts.offset !== undefined && opts.offset > 0) params.set('offset', String(opts.offset));
  if (opts.limit !== undefined) params.set('limit', String(opts.limit));
  if (opts.includeHoles) params.set('include_holes', 'true');
  const qs = params.toString() ? `?${params.toString()}` : '';

  return useQuery({
    queryKey: [
      'object-blocks',
      pool ?? '',
      objsetId ?? '',
      objId ?? '',
      opts.level ?? 'root',
      opts.blkid ?? '0',
      opts.offset ?? 0,
      opts.limit ?? 256,
      Boolean(opts.includeHoles),
    ],
    queryFn: () =>
      apiFetch<ObjectBlocksResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/objsets/${encodeURIComponent(objsetId!)}/objects/${encodeURIComponent(objId!)}/blocks${qs}`
      ),
    enabled:
      (opts.enabled ?? true) &&
      Boolean(pool && objsetId !== undefined && objId !== undefined),
  });
}

export function useBlockRead(
  pool: string | undefined,
  req: BlockReadRequest | null
) {
  return useQuery({
    queryKey: ['block-read', pool ?? '', req],
    queryFn: () =>
      apiFetch<BlockReadResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/blocks/read`,
        {
          method: 'POST',
          body: JSON.stringify(req),
        }
      ),
    enabled: Boolean(pool && req),
    retry: false,
  });
}

export interface SpacemapQueryOpts {
  offset?: number;
  limit?: number;
  op?: 'all' | 'alloc' | 'free';
  txg?: string;
  minTxg?: string;
  maxTxg?: string;
  includeRangeTree?: boolean;
  vdevId?: string;
  metaslabId?: string;
  onlyValid?: boolean;
  enabled?: boolean;
}

function buildSpacemapSearchParams(opts: SpacemapQueryOpts): string {
  const params = new URLSearchParams();
  if (opts.offset !== undefined && opts.offset > 0) params.set('offset', String(opts.offset));
  if (opts.limit !== undefined) params.set('limit', String(opts.limit));
  if (opts.op && opts.op !== 'all') params.set('op', opts.op);
  if (opts.txg && opts.txg.trim()) params.set('txg', opts.txg.trim());
  if (opts.minTxg && opts.minTxg.trim()) params.set('min_txg', opts.minTxg.trim());
  if (opts.maxTxg && opts.maxTxg.trim()) params.set('max_txg', opts.maxTxg.trim());
  if (opts.includeRangeTree !== undefined) {
    params.set('include_range_tree', opts.includeRangeTree ? 'true' : 'false');
  }
  if (opts.vdevId && opts.vdevId.trim()) params.set('vdev_id', opts.vdevId.trim());
  if (opts.metaslabId && opts.metaslabId.trim()) params.set('metaslab_id', opts.metaslabId.trim());
  if (opts.onlyValid) params.set('only_valid', 'true');
  return params.toString() ? `?${params.toString()}` : '';
}

export function useVdevMetaslabs(
  pool: string | undefined,
  vdevId: string | undefined
) {
  return useQuery({
    queryKey: ['vdev-metaslabs', pool ?? '', vdevId ?? ''],
    queryFn: () =>
      apiFetch<VdevMetaslabsResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/vdevs/${encodeURIComponent(vdevId!)}/metaslabs`
      ),
    enabled: Boolean(pool && vdevId !== undefined && vdevId !== ''),
  });
}

export function useMetaslabSpacemap(
  pool: string | undefined,
  vdevId: string | undefined,
  msId: string | undefined,
  opts: SpacemapQueryOpts = {}
) {
  const qs = buildSpacemapSearchParams(opts);
  return useQuery({
    queryKey: [
      'metaslab-spacemap',
      pool ?? '',
      vdevId ?? '',
      msId ?? '',
      opts.offset ?? 0,
      opts.limit ?? 200,
      opts.op ?? 'all',
      opts.txg ?? '',
      opts.minTxg ?? '',
      opts.maxTxg ?? '',
      opts.includeRangeTree ?? true,
    ],
    queryFn: () =>
      apiFetch<MetaslabSpacemapResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/vdevs/${encodeURIComponent(vdevId!)}/metaslabs/${encodeURIComponent(msId!)}/spacemap${qs}`
      ),
    enabled:
      (opts.enabled ?? true) &&
      Boolean(pool && vdevId !== undefined && vdevId !== '' && msId !== undefined && msId !== ''),
  });
}

export function usePoolLogSpacemaps(pool: string | undefined) {
  return useQuery({
    queryKey: ['pool-log-spacemaps', pool ?? ''],
    queryFn: () =>
      apiFetch<PoolLogSpacemapsResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/log-spacemaps`
      ),
    enabled: Boolean(pool),
  });
}

export function useLogSpacemapEntries(
  pool: string | undefined,
  smObj: string | undefined,
  opts: SpacemapQueryOpts = {}
) {
  const qs = buildSpacemapSearchParams(opts);
  return useQuery({
    queryKey: [
      'log-spacemap-entries',
      pool ?? '',
      smObj ?? '',
      opts.offset ?? 0,
      opts.limit ?? 200,
      opts.op ?? 'all',
      opts.txg ?? '',
      opts.minTxg ?? '',
      opts.maxTxg ?? '',
      opts.vdevId ?? '',
      opts.metaslabId ?? '',
      Boolean(opts.onlyValid),
    ],
    queryFn: () =>
      apiFetch<LogSpacemapEntriesResponse>(
        `/api/v1/pools/${encodeURIComponent(pool!)}/log-spacemaps/${encodeURIComponent(smObj!)}${qs}`
      ),
    enabled: (opts.enabled ?? true) && Boolean(pool && smObj !== undefined && smObj !== ''),
  });
}

export function buildBlkptrInspectUrl(pool: string, bp: BlkptrInfo): string | null {
  if (bp.is_hole || bp.is_embedded || bp.dvas.length === 0) return null;
  const dva = bp.dvas[0];
  const params = new URLSearchParams();
  params.set('vdev', dva.vdev);
  params.set('offset', dva.offset_hex);
  params.set('psize', bp.psize);
  params.set('lsize', bp.lsize);
  params.set('compress', String(bp.compress_id));
  params.set('checksum', String(bp.checksum_id));
  params.set('expected', bp.checksum);
  params.set('byteorder', bp.byteorder);
  if (bp.is_gang) params.set('gang', '1');
  params.set('decompress', '1');
  params.set('verify', '1');
  if (bp.level > 0) params.set('indirect', '1');
  return `/pools/${encodeURIComponent(pool)}/blocks?${params.toString()}`;
}

export function buildObjectBlockInspectUrl(
  pool: string,
  objsetId: string,
  objId: string,
  opts: { level?: number; blkid?: string; isSpill?: boolean } = {}
): string {
  const params = new URLSearchParams();
  params.set('objset', objsetId);
  params.set('obj', objId);
  if (opts.isSpill) {
    params.set('spill', '1');
  } else {
    params.set('level', String(opts.level ?? 0));
    params.set('blkid', opts.blkid ?? '0');
  }
  return `/pools/${encodeURIComponent(pool)}/blocks?${params.toString()}`;
}

export function formatBytes(value: string | number): string {
  const n = typeof value === 'string' ? Number(value) : value;
  if (!Number.isFinite(n) || n < 0) return String(value);
  if (n < 1024) return `${n} B`;
  const units = ['KiB', 'MiB', 'GiB', 'TiB', 'PiB'];
  let v = n / 1024;
  let i = 0;
  while (v >= 1024 && i < units.length - 1) {
    v /= 1024;
    i++;
  }
  return `${v.toFixed(v >= 100 ? 0 : v >= 10 ? 1 : 2)} ${units[i]}`;
}

export function formatUtcTimestamp(epochSec: string): string {
  const n = Number(epochSec);
  if (!Number.isFinite(n) || n <= 0) return '—';
  return new Date(n * 1000).toISOString().replace('T', ' ').replace('.000Z', ' UTC');
}

export function collectLeafVdevs(tree: VdevTreeResponse | undefined): VdevNode[] {
  if (!tree) return [];
  const leaves: VdevNode[] = [];
  const walk = (node: VdevNode) => {
    if (node.is_leaf && node.path) {
      leaves.push(node);
    }
    for (const child of node.children) {
      walk(child);
    }
  };
  if (tree.root) walk(tree.root);
  for (const s of tree.spares) walk(s);
  for (const c of tree.l2cache) walk(c);
  return leaves;
}
