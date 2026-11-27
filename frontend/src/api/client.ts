import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import type {
  LabelInspection,
  PoolListResponse,
  PoolSummary,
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

export function useLabels(path: string | undefined) {
  return useQuery({
    queryKey: ['labels', path ?? ''],
    queryFn: () =>
      apiFetch<LabelInspection>(`/api/v1/labels?path=${encodeURIComponent(path!)}`),
    enabled: Boolean(path && path.trim().length > 0),
  });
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
