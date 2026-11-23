export const DASHBOARD_GRID_COLUMNS = 3;
export const DASHBOARD_GRID_ROWS = 6;

export interface DashboardCellBounds {
  x: number;
  y: number;
  width: number;
  height: number;
}

function pixelEdges(size: number, cells: number): number[] {
  return Array.from({length: cells + 1}, (_, index) => Math.round(index * size / cells));
}

export function dashboardCellBounds(
  col: number,
  row: number,
  spanCols: number,
  spanRows: number,
  screenWidth: number,
  screenHeight: number,
): DashboardCellBounds {
  if (![col, row, spanCols, spanRows].every(Number.isSafeInteger) ||
      col < 1 || row < 1 || spanCols < 1 || spanRows < 1 ||
      col + spanCols > DASHBOARD_GRID_COLUMNS + 1 ||
      row + spanRows > DASHBOARD_GRID_ROWS + 1) {
    throw new Error('布局中有组件位置超出屏幕范围，无法生成图片。');
  }
  const x = pixelEdges(screenWidth, DASHBOARD_GRID_COLUMNS);
  const y = pixelEdges(screenHeight, DASHBOARD_GRID_ROWS);
  return {
    x: x[col - 1],
    y: y[row - 1],
    width: x[col + spanCols - 1] - x[col - 1],
    height: y[row + spanRows - 1] - y[row - 1],
  };
}

export function dashboardGridEdges(screenWidth: number, screenHeight: number) {
  return {
    x: pixelEdges(screenWidth, DASHBOARD_GRID_COLUMNS),
    y: pixelEdges(screenHeight, DASHBOARD_GRID_ROWS),
  };
}
